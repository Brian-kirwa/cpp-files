// ============================================================================
//  miniDuck - a tiny in-memory, column-oriented SQL database in C++
//  (inspired by DuckDB, but a learning project, not a real replacement!)
//
//  Supported SQL:
//    CREATE TABLE t (id INT, name TEXT, price DOUBLE)
//    INSERT INTO t VALUES (1, 'pen', 2.5), (2, 'book', 10)
//    SELECT * | col | COUNT(*) | SUM(col) | AVG(col) | MIN(col) | MAX(col)
//           FROM t [WHERE ...] [GROUP BY col] [ORDER BY col [ASC|DESC]] [LIMIT n]
//    DELETE FROM t [WHERE ...]
//    DROP TABLE t
//  WHERE supports: = != <> < <= > >=, IS [NOT] NULL, AND, OR, ( )
//  Shell commands: .tables  .schema  .help  .quit
//
//  Build:  g++ -std=c++17 -O2 -Wall miniduck.cpp -o miniduck
// ============================================================================

#include <iostream>
#include <sstream>
#include <string>
#include <vector>
#include <map>
#include <set>
#include <memory>
#include <algorithm>
#include <stdexcept>
#include <cctype>

// ----------------------------------------------------------------------------
// Small string helpers
// ----------------------------------------------------------------------------
std::string lower(std::string s) { for (auto& c : s) c = (char)std::tolower((unsigned char)c); return s; }
std::string upper(std::string s) { for (auto& c : s) c = (char)std::toupper((unsigned char)c); return s; }

// ----------------------------------------------------------------------------
// 1. VALUES AND TYPES
// ----------------------------------------------------------------------------
// The data types a column can have.
enum class Type { INT, DOUBLE, TEXT };

// A single cell. "kind" tells us which of the fields is actually in use.
// NUL represents SQL NULL (a missing value).
struct Value {
    enum Kind { NUL, INT, DBL, STR } kind = NUL;
    long long i = 0;
    double d = 0;
    std::string s;

    static Value Null()              { return Value(); }
    static Value Int(long long v)    { Value x; x.kind = INT; x.i = v; return x; }
    static Value Dbl(double v)       { Value x; x.kind = DBL; x.d = v; return x; }
    static Value Str(std::string v)  { Value x; x.kind = STR; x.s = std::move(v); return x; }

    bool isNum() const { return kind == INT || kind == DBL; }
    double num() const { return kind == INT ? (double)i : d; }

    // Text shown to the user when printing results.
    std::string toString() const {
        switch (kind) {
            case NUL: return "NULL";
            case INT: return std::to_string(i);
            case DBL: { std::ostringstream o; o << d; return o.str(); }
            default:  return s;
        }
    }
};

// Three-way comparison: returns <0, 0 or >0. NULL sorts before everything.
int compareValues(const Value& a, const Value& b) {
    if (a.kind == Value::NUL || b.kind == Value::NUL)
        return (a.kind != Value::NUL) - (b.kind != Value::NUL);
    if (a.isNum() && b.isNum()) {
        if (a.kind == Value::INT && b.kind == Value::INT) return (a.i > b.i) - (a.i < b.i);
        double x = a.num(), y = b.num();
        return (x > y) - (x < y);
    }
    if (a.kind == Value::STR && b.kind == Value::STR) {
        int c = a.s.compare(b.s);
        return (c > 0) - (c < 0);
    }
    throw std::runtime_error("cannot compare a number with text");
}

// ----------------------------------------------------------------------------
// 2. STORAGE - one vector per column (this is what "columnar" means)
// ----------------------------------------------------------------------------
// Row-stores keep whole rows together. Column-stores (like DuckDB) keep each
// column's values together, which makes scans such as SUM(price) very fast
// because only the needed column is touched.
struct Table {
    std::vector<std::string> names;             // column names (lowercase)
    std::vector<Type> types;                    // column types
    std::vector<std::vector<Value>> cols;       // cols[c][r] = value at column c, row r
    size_t rows = 0;                            // number of rows

    int colIndex(const std::string& n) const {
        for (size_t i = 0; i < names.size(); i++)
            if (names[i] == n) return (int)i;
        throw std::runtime_error("column \"" + n + "\" not found");
    }
};

// ----------------------------------------------------------------------------
// 3. TOKENIZER - turns the SQL text into a list of small pieces (tokens)
// ----------------------------------------------------------------------------
struct Token {
    enum Kind { IDENT, NUM, STR, SYM, END } kind;
    std::string text;
};

std::vector<Token> tokenize(const std::string& sql) {
    std::vector<Token> t;
    size_t i = 0;
    while (i < sql.size()) {
        unsigned char c = (unsigned char)sql[i];
        if (std::isspace(c) || c == ';') { i++; continue; }

        if (std::isalpha(c) || c == '_') {                 // word: keyword/name
            size_t j = i;
            while (j < sql.size() && (std::isalnum((unsigned char)sql[j]) || sql[j] == '_')) j++;
            t.push_back({Token::IDENT, sql.substr(i, j - i)});
            i = j;
        } else if (std::isdigit(c)) {                      // number: 12 or 3.14
            size_t j = i; bool dot = false;
            while (j < sql.size() && (std::isdigit((unsigned char)sql[j]) || (sql[j] == '.' && !dot))) {
                if (sql[j] == '.') dot = true;
                j++;
            }
            t.push_back({Token::NUM, sql.substr(i, j - i)});
            i = j;
        } else if (c == '\'') {                            // string: 'hello' ('' = quote)
            std::string s; i++;
            while (true) {
                if (i >= sql.size()) throw std::runtime_error("unterminated string");
                if (sql[i] == '\'') {
                    if (i + 1 < sql.size() && sql[i + 1] == '\'') { s += '\''; i += 2; continue; }
                    i++; break;
                }
                s += sql[i++];
            }
            t.push_back({Token::STR, s});
        } else {                                           // symbols
            std::string two = sql.substr(i, 2);
            if (two == "<=" || two == ">=" || two == "!=" || two == "<>") {
                t.push_back({Token::SYM, two}); i += 2;
            } else if (std::string("(),*=<>-+.").find((char)c) != std::string::npos) {
                t.push_back({Token::SYM, std::string(1, (char)c)}); i++;
            } else {
                throw std::runtime_error(std::string("unexpected character '") + (char)c + "'");
            }
        }
    }
    t.push_back({Token::END, ""});
    return t;
}

// ----------------------------------------------------------------------------
// 4. PARSER HELPER - walks over the tokens one at a time
// ----------------------------------------------------------------------------
class Parser {
    std::vector<Token> t;
    size_t p = 0;
public:
    explicit Parser(std::vector<Token> toks) : t(std::move(toks)) {}

    const Token& peek() const { return t[p]; }
    Token next() { Token x = t[p]; if (x.kind != Token::END) p++; return x; }
    bool atEnd() const { return t[p].kind == Token::END; }

    bool isKw(const char* kw) const { return t[p].kind == Token::IDENT && upper(t[p].text) == kw; }
    bool acceptKw(const char* kw) { if (isKw(kw)) { p++; return true; } return false; }
    void expectKw(const char* kw) { if (!acceptKw(kw)) throw std::runtime_error(std::string("expected ") + kw); }

    bool isSym(const char* s) const { return t[p].kind == Token::SYM && t[p].text == s; }
    bool acceptSym(const char* s) { if (isSym(s)) { p++; return true; } return false; }
    void expectSym(const char* s) { if (!acceptSym(s)) throw std::runtime_error(std::string("expected '") + s + "'"); }

    // Reads a name (table or column); names are case-insensitive so we lowercase.
    std::string ident() {
        if (t[p].kind != Token::IDENT) throw std::runtime_error("expected a name");
        return lower(t[p++].text);
    }
};

// Reads a constant: 42, -3.5, 'text' or NULL.
Value parseLiteral(Parser& p) {
    bool neg = p.acceptSym("-");
    if (p.peek().kind == Token::NUM) {
        std::string txt = p.next().text;
        if (txt.find('.') != std::string::npos) { double d = std::stod(txt); return Value::Dbl(neg ? -d : d); }
        long long v = std::stoll(txt);
        return Value::Int(neg ? -v : v);
    }
    if (neg) throw std::runtime_error("expected a number after '-'");
    if (p.peek().kind == Token::STR) return Value::Str(p.next().text);
    if (p.acceptKw("NULL")) return Value::Null();
    throw std::runtime_error("expected a value");
}

// ----------------------------------------------------------------------------
// 5. WHERE EXPRESSIONS - parsed into a small tree, then evaluated per row
// ----------------------------------------------------------------------------
struct Expr {
    enum Kind { AND, OR, CMP, COL, LIT } kind = LIT;
    std::string op;                    // for CMP: "=", "<", "ISNULL", ...
    std::string col; int idx = -1;     // for COL: column name and resolved index
    Value lit;                         // for LIT: the constant
    std::unique_ptr<Expr> l, r;        // children
};
using ExprPtr = std::unique_ptr<Expr>;

ExprPtr parseOr(Parser& p);   // forward declaration (they call each other)

ExprPtr parseOperand(Parser& p) {
    auto e = std::make_unique<Expr>();
    if (p.peek().kind == Token::IDENT && !p.isKw("NULL")) { e->kind = Expr::COL; e->col = p.ident(); }
    else { e->kind = Expr::LIT; e->lit = parseLiteral(p); }
    return e;
}

ExprPtr parseCmp(Parser& p) {
    if (p.acceptSym("(")) { auto e = parseOr(p); p.expectSym(")"); return e; }
    auto left = parseOperand(p);
    auto e = std::make_unique<Expr>();
    e->kind = Expr::CMP;
    if (p.acceptKw("IS")) {                                   // x IS [NOT] NULL
        bool neg = p.acceptKw("NOT");
        p.expectKw("NULL");
        e->op = neg ? "NOTNULL" : "ISNULL";
        e->l = std::move(left);
        e->r = std::make_unique<Expr>();                      // dummy NULL literal
        return e;
    }
    if (p.peek().kind != Token::SYM) throw std::runtime_error("expected a comparison operator");
    std::string op = p.peek().text;
    static const std::set<std::string> ops = {"=", "!=", "<>", "<", "<=", ">", ">="};
    if (!ops.count(op)) throw std::runtime_error("unknown operator " + op);
    p.next();
    e->op = op;
    e->l = std::move(left);
    e->r = parseOperand(p);
    return e;
}

ExprPtr parseAnd(Parser& p) {                                 // AND binds tighter than OR
    auto left = parseCmp(p);
    while (p.acceptKw("AND")) {
        auto e = std::make_unique<Expr>();
        e->kind = Expr::AND; e->l = std::move(left); e->r = parseCmp(p);
        left = std::move(e);
    }
    return left;
}

ExprPtr parseOr(Parser& p) {
    auto left = parseAnd(p);
    while (p.acceptKw("OR")) {
        auto e = std::make_unique<Expr>();
        e->kind = Expr::OR; e->l = std::move(left); e->r = parseAnd(p);
        left = std::move(e);
    }
    return left;
}

// Replace column names with column positions so evaluation is fast.
void bind(Expr& e, const Table& t) {
    if (e.kind == Expr::COL) e.idx = t.colIndex(e.col);
    if (e.l) bind(*e.l, t);
    if (e.r) bind(*e.r, t);
}

bool truthy(const Value& v) { return v.kind == Value::INT && v.i != 0; }

// Evaluate the expression for one row. Booleans are represented as INT 0/1.
Value eval(const Expr& e, const Table& t, size_t row) {
    switch (e.kind) {
        case Expr::COL: return t.cols[e.idx][row];
        case Expr::LIT: return e.lit;
        case Expr::AND: return Value::Int(truthy(eval(*e.l, t, row)) && truthy(eval(*e.r, t, row)));
        case Expr::OR:  return Value::Int(truthy(eval(*e.l, t, row)) || truthy(eval(*e.r, t, row)));
        case Expr::CMP: {
            Value a = eval(*e.l, t, row);
            if (e.op == "ISNULL")  return Value::Int(a.kind == Value::NUL);
            if (e.op == "NOTNULL") return Value::Int(a.kind != Value::NUL);
            Value b = eval(*e.r, t, row);
            if (a.kind == Value::NUL || b.kind == Value::NUL) return Value::Int(0);  // NULL = false
            int c = compareValues(a, b);
            if (e.op == "=")  return Value::Int(c == 0);
            if (e.op == "!=" || e.op == "<>") return Value::Int(c != 0);
            if (e.op == "<")  return Value::Int(c < 0);
            if (e.op == "<=") return Value::Int(c <= 0);
            if (e.op == ">")  return Value::Int(c > 0);
            return Value::Int(c >= 0);
        }
    }
    return Value::Int(0);
}

// ----------------------------------------------------------------------------
// 6. QUERY RESULT
// ----------------------------------------------------------------------------
struct Result {
    std::vector<std::string> headers;
    std::vector<std::vector<Value>> rows;
    std::string message;        // used by statements that return no table
    bool isTable = false;
};

// One item of a SELECT list, e.g. "name" or "SUM(price)".
struct SelectItem {
    std::string func;   // "" for plain column, otherwise COUNT/SUM/AVG/MIN/MAX
    std::string col;    // column name or "*"
};

std::string headerOf(const SelectItem& it) {
    return it.func.empty() ? it.col : it.func + "(" + it.col + ")";
}

SelectItem parseItem(Parser& p) {
    if (p.acceptSym("*")) return {"", "*"};
    std::string name = p.ident();
    if (p.isSym("(")) {
        static const std::set<std::string> funcs = {"count", "sum", "avg", "min", "max"};
        if (!funcs.count(name)) throw std::runtime_error("unknown function " + name);
        p.next();
        std::string col = p.acceptSym("*") ? "*" : p.ident();
        p.expectSym(")");
        return {upper(name), col};
    }
    return {"", name};
}

// Compute one aggregate over a set of row numbers. Notice we only read the
// single needed column vector - the benefit of column storage.
Value aggregate(const SelectItem& it, const Table& t, const std::vector<size_t>& rows) {
    if (it.func == "COUNT" && it.col == "*") return Value::Int((long long)rows.size());
    if (it.col == "*") throw std::runtime_error(it.func + "(*) is not valid");
    int ci = t.colIndex(it.col);
    const std::vector<Value>& col = t.cols[ci];

    if (it.func == "COUNT") {                                  // count non-NULL values
        long long n = 0;
        for (size_t r : rows) if (col[r].kind != Value::NUL) n++;
        return Value::Int(n);
    }
    if (it.func == "SUM" || it.func == "AVG") {
        if (t.types[ci] == Type::TEXT) throw std::runtime_error(it.func + " needs a numeric column");
        double sum = 0; long long isum = 0, n = 0;
        for (size_t r : rows) {
            const Value& v = col[r];
            if (v.kind == Value::NUL) continue;
            n++; sum += v.num();
            if (v.kind == Value::INT) isum += v.i;
        }
        if (n == 0) return Value::Null();
        if (it.func == "AVG") return Value::Dbl(sum / (double)n);
        return t.types[ci] == Type::INT ? Value::Int(isum) : Value::Dbl(sum);
    }
    // MIN / MAX
    bool found = false; Value best;
    for (size_t r : rows) {
        const Value& v = col[r];
        if (v.kind == Value::NUL) continue;
        if (!found) { best = v; found = true; continue; }
        int c = compareValues(v, best);
        if ((it.func == "MIN" && c < 0) || (it.func == "MAX" && c > 0)) best = v;
    }
    return found ? best : Value::Null();
}

// Make sure a value fits the column's declared type.
Value coerce(const Value& v, Type t) {
    if (v.kind == Value::NUL) return v;
    if (t == Type::INT && v.kind == Value::INT) return v;
    if (t == Type::DOUBLE && v.kind == Value::INT) return Value::Dbl((double)v.i);
    if (t == Type::DOUBLE && v.kind == Value::DBL) return v;
    if (t == Type::TEXT && v.kind == Value::STR) return v;
    throw std::runtime_error("type mismatch: value '" + v.toString() + "' does not fit the column type");
}

// ----------------------------------------------------------------------------
// 7. THE DATABASE - parses a statement and executes it
// ----------------------------------------------------------------------------
class Database {
    std::map<std::string, Table> tables;

    Table& getTable(const std::string& n) {
        auto it = tables.find(n);
        if (it == tables.end()) throw std::runtime_error("table \"" + n + "\" does not exist");
        return it->second;
    }

    // ---- CREATE TABLE name (col TYPE, ...) ----
    Result doCreate(Parser& p) {
        p.expectKw("TABLE");
        std::string name = p.ident();
        if (tables.count(name)) throw std::runtime_error("table \"" + name + "\" already exists");
        Table t;
        p.expectSym("(");
        do {
            std::string col = p.ident();
            if (p.peek().kind != Token::IDENT) throw std::runtime_error("expected a column type");
            std::string ty = upper(p.next().text);
            Type type;
            if (ty == "INT" || ty == "INTEGER" || ty == "BIGINT") type = Type::INT;
            else if (ty == "DOUBLE" || ty == "FLOAT" || ty == "REAL") type = Type::DOUBLE;
            else if (ty == "TEXT" || ty == "VARCHAR" || ty == "STRING") type = Type::TEXT;
            else throw std::runtime_error("unknown type " + ty);
            if (std::find(t.names.begin(), t.names.end(), col) != t.names.end())
                throw std::runtime_error("duplicate column " + col);
            t.names.push_back(col);
            t.types.push_back(type);
            t.cols.emplace_back();
        } while (p.acceptSym(","));
        p.expectSym(")");
        if (!p.atEnd()) throw std::runtime_error("unexpected text after statement");
        tables[name] = std::move(t);
        return {{}, {}, "Table created.", false};
    }

    // ---- INSERT INTO name VALUES (...), (...) ----
    Result doInsert(Parser& p) {
        p.expectKw("INTO");
        Table& t = getTable(p.ident());
        p.expectKw("VALUES");
        std::vector<std::vector<Value>> newRows;          // parse everything first,
        do {                                              // so a bad row inserts nothing
            p.expectSym("(");
            std::vector<Value> row;
            do { row.push_back(parseLiteral(p)); } while (p.acceptSym(","));
            p.expectSym(")");
            if (row.size() != t.names.size())
                throw std::runtime_error("expected " + std::to_string(t.names.size()) + " values per row");
            for (size_t c = 0; c < row.size(); c++) row[c] = coerce(row[c], t.types[c]);
            newRows.push_back(std::move(row));
        } while (p.acceptSym(","));
        if (!p.atEnd()) throw std::runtime_error("unexpected text after statement");
        for (auto& row : newRows)
            for (size_t c = 0; c < row.size(); c++) t.cols[c].push_back(row[c]);   // append per column
        t.rows += newRows.size();
        return {{}, {}, "Inserted " + std::to_string(newRows.size()) + " row(s).", false};
    }

    // ---- DELETE FROM name [WHERE ...] ----
    Result doDelete(Parser& p) {
        p.expectKw("FROM");
        Table& t = getTable(p.ident());
        ExprPtr where;
        if (p.acceptKw("WHERE")) { where = parseOr(p); bind(*where, t); }
        if (!p.atEnd()) throw std::runtime_error("unexpected text after statement");
        std::vector<size_t> keep;
        for (size_t r = 0; r < t.rows; r++)
            if (where && !truthy(eval(*where, t, r))) keep.push_back(r);   // keep non-matching
        size_t deleted = t.rows - keep.size();
        for (auto& col : t.cols) {                                          // rebuild each column
            std::vector<Value> nc;
            for (size_t r : keep) nc.push_back(col[r]);
            col = std::move(nc);
        }
        t.rows = keep.size();
        return {{}, {}, "Deleted " + std::to_string(deleted) + " row(s).", false};
    }

    // ---- DROP TABLE name ----
    Result doDrop(Parser& p) {
        p.expectKw("TABLE");
        std::string name = p.ident();
        getTable(name);
        tables.erase(name);
        return {{}, {}, "Table dropped.", false};
    }

    // ---- SELECT ... ----
    Result doSelect(Parser& p) {
        std::vector<SelectItem> items;
        do { items.push_back(parseItem(p)); } while (p.acceptSym(","));
        p.expectKw("FROM");
        Table& t = getTable(p.ident());

        ExprPtr where;
        if (p.acceptKw("WHERE")) { where = parseOr(p); bind(*where, t); }

        bool hasGroup = false; std::string groupCol;
        if (p.acceptKw("GROUP")) { p.expectKw("BY"); groupCol = p.ident(); hasGroup = true; }

        bool hasOrder = false, desc = false; SelectItem orderItem;
        if (p.acceptKw("ORDER")) {
            p.expectKw("BY"); orderItem = parseItem(p); hasOrder = true;
            if (p.acceptKw("DESC")) desc = true; else p.acceptKw("ASC");
        }

        long long limit = -1;
        if (p.acceptKw("LIMIT")) limit = parseLiteral(p).i;
        if (!p.atEnd()) throw std::runtime_error("unexpected text after statement");

        // Step 1: WHERE filter -> list of matching row numbers
        std::vector<size_t> rows;
        for (size_t r = 0; r < t.rows; r++)
            if (!where || truthy(eval(*where, t, r))) rows.push_back(r);

        bool isAgg = hasGroup;
        for (auto& it : items) if (!it.func.empty()) isAgg = true;

        Result res;
        res.isTable = true;

        if (!isAgg) {
            // ---- Plain query: sort the row numbers, then project the columns ----
            std::vector<int> proj;
            for (auto& it : items) {
                if (it.col == "*") {
                    for (size_t c = 0; c < t.names.size(); c++) { proj.push_back((int)c); res.headers.push_back(t.names[c]); }
                } else { proj.push_back(t.colIndex(it.col)); res.headers.push_back(it.col); }
            }
            if (hasOrder) {
                if (!orderItem.func.empty()) throw std::runtime_error("ORDER BY aggregate needs an aggregate query");
                int oi = t.colIndex(orderItem.col);
                std::stable_sort(rows.begin(), rows.end(), [&](size_t a, size_t b) {
                    int c = compareValues(t.cols[oi][a], t.cols[oi][b]);
                    return desc ? c > 0 : c < 0;
                });
            }
            for (size_t r : rows) {
                std::vector<Value> out;
                for (int c : proj) out.push_back(t.cols[c][r]);
                res.rows.push_back(std::move(out));
            }
        } else {
            // ---- Aggregate query: split rows into groups, compute per group ----
            int gi = hasGroup ? t.colIndex(groupCol) : -1;
            std::vector<std::vector<size_t>> groups;
            if (hasGroup) {
                std::map<std::string, size_t> where_;           // group key -> group number
                for (size_t r : rows) {
                    const Value& v = t.cols[gi][r];
                    std::string key = std::to_string((int)v.kind) + ":" + v.toString();
                    auto f = where_.find(key);
                    if (f == where_.end()) { where_[key] = groups.size(); groups.push_back({r}); }
                    else groups[f->second].push_back(r);
                }
            } else {
                groups.push_back(rows);                         // one group = all rows
            }
            for (auto& it : items) {
                if (it.func.empty() && (!hasGroup || it.col != groupCol))
                    throw std::runtime_error("column \"" + it.col + "\" must appear in GROUP BY or inside an aggregate");
                res.headers.push_back(headerOf(it));
            }
            for (auto& g : groups) {
                std::vector<Value> out;
                for (auto& it : items)
                    out.push_back(it.func.empty() ? t.cols[gi][g[0]] : aggregate(it, t, g));
                res.rows.push_back(std::move(out));
            }
            if (hasOrder) {                                     // sort by an output column
                std::string h = headerOf(orderItem);
                auto f = std::find(res.headers.begin(), res.headers.end(), h);
                if (f == res.headers.end()) throw std::runtime_error("ORDER BY " + h + " must be in the SELECT list");
                size_t oi = f - res.headers.begin();
                std::stable_sort(res.rows.begin(), res.rows.end(),
                    [&](const std::vector<Value>& a, const std::vector<Value>& b) {
                        int c = compareValues(a[oi], b[oi]);
                        return desc ? c > 0 : c < 0;
                    });
            }
        }
        if (limit >= 0 && (long long)res.rows.size() > limit) res.rows.resize((size_t)limit);
        return res;
    }

public:
    // Entry point: look at the first keyword and dispatch.
    Result execute(const std::string& sql) {
        Parser p(tokenize(sql));
        if (p.atEnd()) return {{}, {}, "", false};
        if (p.acceptKw("CREATE")) return doCreate(p);
        if (p.acceptKw("INSERT")) return doInsert(p);
        if (p.acceptKw("SELECT")) return doSelect(p);
        if (p.acceptKw("DELETE")) return doDelete(p);
        if (p.acceptKw("DROP"))   return doDrop(p);
        throw std::runtime_error("unsupported statement (try .help)");
    }

    const std::map<std::string, Table>& all() const { return tables; }
};

// ----------------------------------------------------------------------------
// 8. PRETTY PRINTING of a result as an ASCII table
// ----------------------------------------------------------------------------
void printResult(const Result& r) {
    if (!r.isTable) { if (!r.message.empty()) std::cout << r.message << "\n"; return; }

    std::vector<size_t> w;                                   // column widths
    for (auto& h : r.headers) w.push_back(h.size());
    for (auto& row : r.rows)
        for (size_t c = 0; c < row.size(); c++) w[c] = std::max(w[c], row[c].toString().size());

    auto line = [&]() {
        std::cout << "+";
        for (size_t c = 0; c < w.size(); c++) std::cout << std::string(w[c] + 2, '-') << "+";
        std::cout << "\n";
    };
    auto cell = [&](const std::string& s, size_t width, bool right) {
        std::string pad(width - s.size(), ' ');
        std::cout << " " << (right ? pad + s : s + pad) << " |";
    };

    line();
    std::cout << "|";
    for (size_t c = 0; c < w.size(); c++) cell(r.headers[c], w[c], false);
    std::cout << "\n";
    line();
    for (auto& row : r.rows) {
        std::cout << "|";
        for (size_t c = 0; c < row.size(); c++) cell(row[c].toString(), w[c], row[c].isNum());
        std::cout << "\n";
    }
    line();
    std::cout << r.rows.size() << " row(s)\n";
}

// Split input on ';' (ignoring semicolons inside 'strings').
// Whatever comes after the last ';' is returned in "rest" (an unfinished statement).
std::vector<std::string> splitStatements(const std::string& s, std::string& rest) {
    std::vector<std::string> out;
    std::string cur;
    bool inStr = false;
    for (char c : s) {
        if (c == '\'') inStr = !inStr;
        if (c == ';' && !inStr) { out.push_back(cur); cur.clear(); }
        else cur += c;
    }
    rest = cur;
    return out;
}

bool blank(const std::string& s) {
    return std::all_of(s.begin(), s.end(), [](unsigned char c) { return std::isspace(c); });
}

// ----------------------------------------------------------------------------
// 9. THE INTERACTIVE SHELL (REPL = read, evaluate, print, loop)
// ----------------------------------------------------------------------------
int main() {
    Database db;
    std::cout << "miniDuck v0.1  -  type .help for help, end SQL with ';'\n";

    std::string buffer, line;
    while (true) {
        std::cout << (blank(buffer) ? "miniduck> " : "      ...> ") << std::flush;
        if (!std::getline(std::cin, line)) break;            // Ctrl+D / end of input

        // Lines starting with '.' are shell commands, not SQL
        if (blank(buffer) && !line.empty() && line[0] == '.') {
            std::string cmd = lower(line);
            if (cmd == ".quit" || cmd == ".exit") break;
            else if (cmd == ".tables") {
                for (auto& kv : db.all()) std::cout << kv.first << "  (" << kv.second.rows << " rows)\n";
            } else if (cmd == ".schema") {
                for (auto& kv : db.all()) {
                    std::cout << kv.first << " (";
                    for (size_t c = 0; c < kv.second.names.size(); c++) {
                        static const char* tn[] = {"INT", "DOUBLE", "TEXT"};
                        std::cout << (c ? ", " : "") << kv.second.names[c] << " " << tn[(int)kv.second.types[c]];
                    }
                    std::cout << ")\n";
                }
            } else {
                std::cout << "Commands: .tables  .schema  .quit\n"
                             "SQL: CREATE TABLE, INSERT INTO ... VALUES, SELECT (WHERE/GROUP BY/ORDER BY/LIMIT),\n"
                             "     DELETE FROM, DROP TABLE.  Aggregates: COUNT SUM AVG MIN MAX\n";
            }
            continue;
        }

        buffer += line + "\n";
        std::string rest;
        for (auto& stmt : splitStatements(buffer, rest)) {
            if (blank(stmt)) continue;
            try { printResult(db.execute(stmt)); }
            catch (const std::exception& e) { std::cout << "Error: " << e.what() << "\n"; }
        }
        buffer = blank(rest) ? "" : rest;                    // keep any unfinished statement
    }
    return 0;
}
// ============================================================
//  Classic Snake Game in C++ (console version)
//  Controls: W = up, A = left, S = down, D = right, Q = quit
//  Works on Windows, Linux and macOS.
// ============================================================

#include <iostream>   // std::cout for drawing
#include <string>     // std::string to build the screen
#include <deque>      // std::deque to store the snake's body
#include <cstdlib>    // rand(), srand()
#include <ctime>      // time() to seed the random generator
#include <chrono>     // time durations for the game speed
#include <thread>     // sleep_for to slow the game down

// ---------- Platform specific code (keyboard input) ----------
// A console normally waits for ENTER and doesn't let us check for
// a key without blocking. These helpers fix that on each OS.
#ifdef _WIN32
    #include <conio.h>     // _kbhit(), _getch()
    #include <windows.h>   // console settings

    void setupTerminal() {
        // Turn on ANSI escape codes (used to move the cursor / clear screen)
        HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
        DWORD mode = 0;
        GetConsoleMode(h, &mode);
        SetConsoleMode(h, mode | 0x0004); // ENABLE_VIRTUAL_TERMINAL_PROCESSING
    }
    void restoreTerminal() {}                 // nothing to restore on Windows
    bool keyPressed()      { return _kbhit(); } // is a key waiting?
    char readKey()         { return _getch(); } // read it without pressing ENTER
#else
    #include <termios.h>
    #include <unistd.h>
    #include <sys/select.h>

    static termios oldSettings;  // saved so we can restore the terminal later

    void setupTerminal() {
        tcgetattr(STDIN_FILENO, &oldSettings);   // save current settings
        termios raw = oldSettings;
        raw.c_lflag &= ~(ICANON | ECHO);         // no ENTER needed, don't echo keys
        tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    }
    void restoreTerminal() {
        tcsetattr(STDIN_FILENO, TCSANOW, &oldSettings);
    }
    bool keyPressed() {
        // Ask the OS "is there input waiting?" with a zero timeout (no blocking)
        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(STDIN_FILENO, &fds);
        timeval tv = {0, 0};
        return select(STDIN_FILENO + 1, &fds, nullptr, nullptr, &tv) > 0;
    }
    char readKey() {
        char c = 0;
        read(STDIN_FILENO, &c, 1);
        return c;
    }
#endif

// ---------- Game data ----------
const int WIDTH  = 30;   // number of columns inside the board
const int HEIGHT = 15;   // number of rows inside the board

// A simple (x, y) position on the board
struct Point {
    int x, y;
    bool operator==(const Point& o) const { return x == o.x && y == o.y; }
};

// The four directions the snake can move in
enum Direction { UP, DOWN, LEFT, RIGHT };

// Put the food at a random free cell (never on top of the snake)
Point spawnFood(const std::deque<Point>& snake) {
    while (true) {
        Point f = { rand() % WIDTH, rand() % HEIGHT };
        bool onSnake = false;
        for (const Point& p : snake)
            if (p == f) { onSnake = true; break; }
        if (!onSnake) return f;   // found an empty cell
    }
}

// Draw the whole board in one go
void draw(const std::deque<Point>& snake, const Point& food, int score) {
    std::string screen = "\033[H";            // move cursor to top-left (no flicker)

    screen += std::string(WIDTH + 2, '#') + "\n";      // top wall
    for (int y = 0; y < HEIGHT; y++) {
        screen += '#';                                  // left wall
        for (int x = 0; x < WIDTH; x++) {
            Point cell = {x, y};
            if (cell == snake.front())      screen += 'O';  // snake head
            else if (cell == food)          screen += '*';  // food
            else {
                bool body = false;
                for (const Point& p : snake)
                    if (p == cell) { body = true; break; }
                screen += body ? 'o' : ' ';                  // body or empty
            }
        }
        screen += "#\n";                                // right wall
    }
    screen += std::string(WIDTH + 2, '#') + "\n";      // bottom wall
    screen += "Score: " + std::to_string(score) + "   (W/A/S/D to move, Q to quit)\n";

    std::cout << screen << std::flush;                  // print everything at once
}

int main() {
    srand((unsigned)time(nullptr));   // seed random numbers so food differs each game
    setupTerminal();
    std::cout << "\033[2J\033[?25l";  // clear screen and hide the cursor

    // The snake is a list of points; front() is the head, back() is the tail.
    std::deque<Point> snake = { {WIDTH / 2, HEIGHT / 2} };
    Direction dir = RIGHT;            // starting direction
    Point food = spawnFood(snake);
    int score = 0;
    bool gameOver = false;

    // ---------- Main game loop ----------
    while (!gameOver) {
        // 1) INPUT: read every waiting key, keep the latest valid one
        while (keyPressed()) {
            char c = readKey();
            // The snake can't reverse straight into itself, so we block opposite turns
            if ((c == 'w' || c == 'W') && dir != DOWN)  dir = UP;
            if ((c == 's' || c == 'S') && dir != UP)    dir = DOWN;
            if ((c == 'a' || c == 'A') && dir != RIGHT) dir = LEFT;
            if ((c == 'd' || c == 'D') && dir != LEFT)  dir = RIGHT;
            if (c == 'q' || c == 'Q') gameOver = true;
        }

        // 2) UPDATE: work out where the head goes next
        Point head = snake.front();
        switch (dir) {
            case UP:    head.y--; break;
            case DOWN:  head.y++; break;
            case LEFT:  head.x--; break;
            case RIGHT: head.x++; break;
        }

        // Collision with a wall?
        if (head.x < 0 || head.x >= WIDTH || head.y < 0 || head.y >= HEIGHT)
            gameOver = true;

        // Collision with itself?
        for (const Point& p : snake)
            if (p == head) gameOver = true;

        if (gameOver) break;

        snake.push_front(head);       // the snake grows a new head in front

        if (head == food) {
            score += 10;              // ate the food: keep the tail (snake grows)
            food = spawnFood(snake);  // and place new food
        } else {
            snake.pop_back();         // didn't eat: remove the tail (snake just moves)
        }

        // 3) RENDER: show the new state
        draw(snake, food, score);

        // 4) WAIT: controls game speed (lower = faster)
        std::this_thread::sleep_for(std::chrono::milliseconds(120));
    }

    // ---------- Game over ----------
    std::cout << "\033[?25h";         // show the cursor again
    std::cout << "\nGame Over! Final score: " << score << "\n";
    restoreTerminal();
    return 0;
}
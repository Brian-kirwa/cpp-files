#include <iostream>
#include<cmath>
using namespace std;
int main(){
srand(time(0));
int num=rand()%100+1;
int guess;
int tries;
do{
    cout<<"Enter your guess:"<<endl;
    cin>>guess;
    tries++;
    if (guess>num){
      cout<<"Your Guess is too high"<<endl;
    }
    else if (guess<num){
     cout<<"Your quess is too low"<<endl;
    }
    else{
        cout<<"You Guessed correctly"<<endl;
    }
}while(guess!=num);



    return 0;
}

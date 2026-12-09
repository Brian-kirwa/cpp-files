//pass an array to the function
#include<iostream>
using namespace std;
double gettotal(double prices[],int size);
int main(){
double prices[]={55.0,40.0,60.2,44.8};
int size=sizeof(prices)/sizeof(prices[0]);
double total=gettotal(prices,size);

cout<<"$"<<total;
return 0;
}
double gettotal(double prices[],int size){
    double total=0;
    for(int i=0;i<size;i++){
        total+=prices[i];
    }
    return total;
}
//searching an array of element
#include <iostream>
using namespace std;
int myarry(int array[],int size,int element);
int main(){
int numbers[]={1,2,4,5,6,7,8,9,10};
int size=sizeof(numbers)/sizeof(numbers[0]);
int index;
int mynum;
cout<<"Enter an Element to search for:"<<"\n";
cin>>mynum;
index=myarry(numbers,size,mynum);
if (index!=-1){
    cout<<mynum<< "is at index"<<index;
}
else{
   cout<<"Not found";
}
return 0;
}
int myarry(int array[],int size,int element){
  for(int i=0;i<size;i++){
    if(array[i]==element){
        return i;
    }
  }    
    return -1;

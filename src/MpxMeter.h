#pragma once
#include <stdint.h>
#include <math.h>
#include <string.h>
// One mean square per wall-clock second, equally weighted regardless of UI load.
struct MpxMeter {
  float seconds[60];
  uint32_t start,last;
  int used,pos,frames;
  double sum,squares;
  void reset(uint32_t now) {
    start=last=now;
    used=pos=frames=0;
    sum=squares=0;
  }
  float current() const {
    if(!frames) return 0;
    double m=sum/frames;
    return fmax(0.,squares/frames-m*m);
  }
  float add(uint32_t now,float mean,float meanSquare){
    if(now-last>500 || now-start>=2000) reset(now);
    last=now;
    if(now-start>=1000){
      if(frames){
        seconds[pos]=current();
        pos=(pos+1)%60;
        if(used<60) ++used;
      }
      start+=1000;
      frames=0;sum=squares=0;
    }
    sum+=mean;
    squares+=meanSquare;
    ++frames;
    double p=0;
    for(int i=0;i<used;i++)p+=seconds[i];
    if(used==60) p/=60;
    else {
      double f=(now-start+1)*0.001;
      p=(p+current()*f)/(used+f);
    }
    return p>0 ? 10*log10(p*2/(19.*19.)) : NAN;
  }
};

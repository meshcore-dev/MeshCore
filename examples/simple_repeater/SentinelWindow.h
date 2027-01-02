#pragma once
#include <stdint.h>
#include <string.h>

// Public review only. No raw text retained. Fingerprints can collide.
class SentinelWindow {
  struct Entry { uint64_t body; uint32_t sender, time; };
  static_assert(sizeof(Entry)==16,"review entry");
  Entry entries[1024]={};
  unsigned count=0;
  uint32_t last=0;
  static bool digit(char c){return c>='0' && c<='9';}
  static bool word(char c){return digit(c)||(c>='a'&&c<='z')||c=='_'||uint8_t(c)>=128;}
public:
  static unsigned normalize(char* out,const char* s,size_t n){
    unsigned k=0;
    bool gap=false;
    for(size_t i=0;i<n;++i){
      unsigned char c=s[i];
      if(c<=32){gap=k>0;continue;}
      if(gap)out[k++]=' ';
      gap=false;
      out[k++]=(c>='A'&&c<='Z')?c+32:c;
    }
    out[k]=0;
    return k;
  }
  static uint64_t tag(const char* s,unsigned n){
    uint64_t h=14695981039346656037ULL;
    for(unsigned i=0;i<n;++i)h=(h^uint8_t(s[i]))*1099511628211ULL;
    return h;
  }
  static bool routine(const char* s){
    if(!strncmp(s,"@[",2))return true;
    const char* greetings[]={"goedemorgen","goede morgen","goeiemorgen","goeie morgen","goedenmorgen","goedemiddag","goede middag","goedenavond","goede avond","goeiemiddag","goeieavond"};
    for(auto g:greetings)if(!strncmp(s,g,strlen(g))&&!word(s[strlen(g)]))return true;
    const char* simple[]={"test","testen","testje","testbericht","testing","radio","check","radiocheck","ping","pong","hello","hoi","hallo","good","morning","mc","radar","even","een","korte","kort"};
    while(*s){
      if(!word(*s)){++s;continue;}
      const char* p=s;
      bool ok=true;
      while(word(*s)){ok=ok&&digit(*s);++s;}
      for(auto w:simple)if(strlen(w)==size_t(s-p)&&!memcmp(p,w,s-p)){ok=true;break;}
      if(!ok)return false;
    }
    return true;
  }
public:
  void clear(){count=last=0;}
  bool inspect(const char* a,size_t x,const char* b,size_t y,uint32_t now){
    if(now<last)clear();
    last=now;
    if(x>255||y>255)return false;
    char buf[256];
    unsigned n=normalize(buf,a,x);
    while(n&&digit(buf[n-1]))--n;
    while(n&&strchr(" _-",buf[n-1]))--n;
    if(!n)return false;
    uint32_t sender=uint32_t(tag(buf,n));
    n=normalize(buf,b,y);
    unsigned chars=0;
    for(unsigned i=0;i<n;++i)chars+=(uint8_t(buf[i])&192)!=128;
    if(chars<12||routine(buf))return false;
    uint64_t body=tag(buf,n);
    unsigned others=0,keep=0;
    for(unsigned i=0;i<count;++i){
      const Entry e=entries[i];
      if(now-e.time>604800)continue;
      if(e.body==body){
        if(e.sender==sender)continue;
        others+=e.time<now;
      }
      if(keep!=i)entries[keep]=e;
      ++keep;
    }
    if(keep==1024){--keep;memmove(entries,entries+1,keep*sizeof(Entry));}
    entries[keep]={body,sender,now};
    count=keep+1;
    return others>=2;
  }
};

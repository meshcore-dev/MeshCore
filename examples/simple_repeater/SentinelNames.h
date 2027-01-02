#pragma once
#include "SentinelWindow.h"

// Public channel only. Receipt timestamps in seconds. Fingerprints are
// evidence for review and cannot authenticate a sender.
class SentinelNames {
  struct Entry {
    uint64_t body;
    uint32_t stem, stamp, parts[4];
  };
  struct Token { uint32_t key, stamp; };
  Entry history[480];
  Token learned[320];
  unsigned count=0, committed=0, used=0;
  uint32_t last=0;

  static char lower(char c){return c>='A'&&c<='Z'?c+32:c;}
  static bool letter(char c){return lower(c)>='a'&&lower(c)<='z';}
  static uint32_t hash(const char* p,size_t n){
    uint32_t v=2166136261U;
    for(size_t i=0;i<n;++i)v=(v^uint8_t(lower(p[i])))*16777619U;
    return v?v:1;
  }
  static bool parse(Entry& e,const char* s,size_t n,size_t& digits){
    while(n&&uint8_t(s[n-1])<=32)--n;
    size_t end=n;
    while(n&&s[n-1]>='0'&&s[n-1]<='9')--n;
    digits=end-n;
    if(!n)return false;
    e.stem=hash(s,n);
    size_t start=0;
    if(n>=6&&lower(s[0])=='n'&&lower(s[1])=='l'&&s[2]=='-'&&letter(s[3])&&letter(s[4])){
      if(s[5]=='-')start=6;
      else if(n>=7&&letter(s[5])&&s[6]=='-')start=7;
    }
    unsigned k=0;
    for(size_t i=start;i<=n;++i){
      bool sep=i==n||s[i]=='-'||s[i]=='_'||s[i]==' ';
      if(!sep&&!(i>start&&s[i-1]>='a'&&s[i-1]<='z'&&s[i]>='A'&&s[i]<='Z'))continue;
      if(i>start){
        if(k==4)return false;
        e.parts[k++]=hash(s+start,i-start);
      }
      start=i+sep;
    }
    return k!=0;
  }
  unsigned findToken(uint32_t key) const {
    unsigned i=0;
    while(i<used&&learned[i].key!=key)++i;
    return i;
  }
  void train(const Entry& e){
    for(auto key:e.parts){
      if(!key)break;
      unsigned i=findToken(key);
      if(i==used){
        if(used<320)++used;
        else{
          i=0;
          for(unsigned j=1;j<used;++j)if(learned[j].stamp<learned[i].stamp)i=j;
        }
      }
      learned[i]={key,last};
    }
  }
  unsigned others(const Entry& e) const {
    unsigned hits=0;
    for(unsigned i=0;i<committed;++i)
      if(history[i].body==e.body&&history[i].stem!=e.stem)++hits;
    return hits;
  }
  void advance(uint32_t now){
    // Resolve the previous second against its original history snapshot.
    for(unsigned i=committed;i<count;++i){
      const Entry& e=history[i];
      if(others(e)<2)continue;
      train(e);
      for(unsigned j=0;j<committed;++j)
        if(history[j].body==e.body&&history[j].stem!=e.stem)train(history[j]);
    }
    unsigned keep=0;
    for(unsigned i=0;i<count;++i){
      if(now-history[i].stamp>604800)continue;
      if(i>=committed){
        for(unsigned j=0;j<keep;++j){
          if(history[j].body==history[i].body&&history[j].stem==history[i].stem){
            memmove(history+j,history+j+1,(keep-j-1)*sizeof(Entry));
            --keep;
            break;
          }
        }
      }
      history[keep++]=history[i];
    }
    count=committed=keep;
    last=now;
  }
public:
  void clear(){count=committed=used=last=0;}
  bool inspect(const char* a,size_t x,const char* b,size_t y,uint32_t now){
    if(now<last)clear();
    if(now!=last)advance(now);
    if(x>255||y>255)return false;
    char buf[256];
    unsigned n=SentinelWindow::normalize(buf,b,y), chars=0;
    for(unsigned i=0;i<n;++i)chars+=(uint8_t(buf[i])&192)!=128;
    if(chars<12||chars>90||!strncmp(buf,"@[",2))return false;
    Entry e={};
    size_t digits=0;
    if(!parse(e,a,x,digits))return false;
    e.stamp=now;
    e.body=14695981039346656037ULL;
    for(unsigned i=0;i<n;++i)e.body=(e.body^uint8_t(buf[i]))*1099511628211ULL;
    bool match=(digits==0||digits==2)&&others(e)&&!SentinelWindow::routine(buf);
    if(match)for(auto key:e.parts){
      if(!key)break;
      unsigned i=findToken(key);
      if(i==used||now-learned[i].stamp>=86400){match=false;break;}
    }
    if(count==480){
      if(!committed)return match;
      --committed;
      memmove(history,history+1,--count*sizeof(Entry));
    }
    history[count++]=e;
    return match;
  }
};
static_assert(sizeof(SentinelNames)<=18000,"name review RAM budget");

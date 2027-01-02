#include "../examples/simple_repeater/SentinelNames.h"
#include <assert.h>

static SentinelNames names;
static bool observe(const char* sender, uint32_t t, const char* text="synthetic payload") {
  return names.inspect(sender, strlen(sender), text, strlen(text), t);
}
int main() {
  assert(!observe("RedBlue",1));
  assert(!observe("BlueGreen",2));
  assert(!observe("GreenRed",3));
  assert(!observe("RedGreen",3));
  assert(observe("GreenBlue42",4));
  assert(!observe("GreenBlue1",4));
  assert(!observe("GreenBlue42",4,"different message"));
  assert(!observe("GreenBlue42",86404));
  assert(!observe("GreenBlue42",2));
  names.clear();
  for (unsigned i=1;i<=600;++i) {
    assert(!observe("RedBlue",i,"Goedemorgen iedereen"));
    assert(!observe("BlueGreen",i,"Goedemorgen iedereen"));
    assert(!observe("GreenRed",i,"Goedemorgen iedereen"));
  }
}

# Sentinel 1.0 name review example

Run from the root with a C++11 compiler.

```sh
c++ -std=c++11 -Wall -Wextra -Werror sentinel/names_example.cpp -o /tmp/names_example
/tmp/names_example
```

This optional example has no forwarding hook. Feed one static SentinelNames
instance with already parsed Public display names, text and local receipt
seconds. Reset with clear() between independent streams.

A third distinct name stem using a matching text teaches name parts for
24 hours. Updates become visible in the next second. A review hit requires
a prior copy under another stem and learned components. The history holds
up to 480 observations for seven days and 320 learned components, with a
static limit of 18,000 bytes. Keep the instance off small thread stacks.
Fingerprints can collide and display names are unverified. Use matches
for review only. The test uses synthetic strings.

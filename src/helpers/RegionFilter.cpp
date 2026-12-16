#include "RegionFilter.h"

namespace {
// Cumulative last word by number of extra regions. A prime q with d
// dimensions needs q + q^2 + ... + q^d words, sharing lower dimensions.
constexpr uint16_t uncapped[] = {0, 8192, 33676, 40915, 57019, 60924, 62016, 64203, 64713, 65225};
constexpr uint16_t capped[] = {0, 500, 806, 961, 991, 1023};
struct Tier {
  uint8_t prime;
  uint8_t dimensions;
};
constexpr Tier tiers[] = {{131, 2}, {19, 3}, {11, 4}, {5, 5}, {3, 7}, {2, 9}};
constexpr Tier compact[] = {{17,2},{5,3},{2,5}};

// Find a nonzero equation through every point by reducing rows [1, x1, ..., xd]
// modulo q. The first free column gives the shortest normalized equation.
uint16_t fit(const uint32_t* hashes, unsigned count, const Tier& tier) {
  constexpr unsigned width = RegionFilter::MAX_EXTRA + 1;
  uint8_t basis[width][width] = {};
  const unsigned q = tier.prime, d = tier.dimensions;
  unsigned pivots = 0;
  for (unsigned i = 0; i < count; ++i) {
    uint8_t row[width] = {1};
    uint32_t h = hashes[i];
    for (unsigned j = 1; j <= d; ++j) {
      row[j] = h % q;
      h /= q;
    }
    for (unsigned j = 0; j <= d; ++j) {
      if (!row[j]) continue;
      if (!basis[j][j]) {
        if (++pivots > d) return 0;
        unsigned inverse = 1;
        while (inverse * row[j] % q != 1) ++inverse;
        for (unsigned k = j; k <= d; ++k) basis[j][k] = row[k] * inverse % q;
        break;
      }
      for (unsigned k = j + 1; k <= d; ++k) {
        row[k] = (row[k] + (q - row[j]) * basis[j][k]) % q;
      }
    }
  }

  unsigned degree = 1;
  while (degree < d && basis[degree][degree]) ++degree;

  uint8_t a[width];
  a[degree] = 1;
  unsigned rank = 0;
  for (int j = degree - 1; j >= 0; --j) {
    unsigned sum = 0;
    for (unsigned k = j + 1; k <= degree; ++k) sum += basis[j][k] * a[k];
    a[j] = (q - sum % q) % q;
    rank = rank * q + a[j] + 1;  // bijective base q, leading coefficient implicit
  }
  return rank;
}
}

uint16_t RegionFilter::encode(const uint32_t* hashes, unsigned count, bool bounded) {
  if (!count || count > MAX_EXTRA) return 0;
  const uint16_t* lastWord = bounded ? capped : uncapped;
  uint16_t single = hashes[0] % lastWord[1];
  unsigned i = 1;
  while (i < count && hashes[i] % lastWord[1] == single) ++i;
  if (i == count) return single + 1;

  uint16_t base = bounded ? 500 : 16384;
  const Tier* selected = bounded ? compact : tiers;
  unsigned tierCount = bounded ? 3 : sizeof(tiers)/sizeof(tiers[0]);
  for (unsigned ti=0; ti<tierCount; ++ti) {
    const auto& tier = selected[ti];
    uint16_t rank = fit(hashes, count, tier);
    if (rank) return base + rank;
    base = bounded ? (ti == 0 ? 500 : ti == 1 ? 806 : 961) : (tier.dimensions == 2 ? 33676 : uncapped[tier.dimensions]);
  }
  return 0;
}

RegionFilter::RegionFilter(uint16_t word, bool bounded) : word(word), bounded(bounded) {
  const uint16_t* lastWord = bounded ? capped : uncapped;
  if (word <= lastWord[1]) return;
  uint16_t base = bounded ? 500 : 16384;
  const Tier* selected = bounded ? compact : tiers;
  unsigned tierCount = bounded ? 3 : sizeof(tiers)/sizeof(tiers[0]);
  for (unsigned ti=0; ti<tierCount; ++ti) {
    const auto& tier = selected[ti];
    uint16_t end = bounded ? (ti == 0 ? 806 : ti == 1 ? 961 : 1023) : uncapped[tier.dimensions];
    if (word <= end) {
      q = tier.prime;
      unsigned rank = word - base;
      while (rank) {
        --rank;
        coeff[degree++] = rank % q;
        rank /= q;
      }
      return;
    }
    base = bounded ? (ti == 0 ? 500 : ti == 1 ? 806 : 961) : (tier.dimensions == 2 ? 33676 : uncapped[tier.dimensions]);
  }
}

bool RegionFilter::matches(uint32_t hash) const {
  if (!q) return word == 1 + hash % (bounded ? capped[1] : uncapped[1]);
  unsigned sum = coeff[0];
  for (unsigned i = 1; i < degree; ++i) {
    sum += coeff[i] * (hash % q);
    hash /= q;
  }
  return (sum + hash % q) % q == 0;
}

bool RegionFilter::exceedsLimit(uint16_t word, uint8_t regions, bool bounded) {
  if (!regions) return false;
  if (bounded) return regions <= 6 && word > capped[regions - 1];
  return regions <= MAX_EXTRA + 1 && word > uncapped[regions - 1];
}

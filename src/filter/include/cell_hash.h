// Copyright Paul Manias (c) 2026-2027.  SPDX-License-Identifier: LGPL-3.0-or-later

#pragma once

#include <cstdint>

// The splitmix64 finaliser.  Successive splitmix64 outputs from a state S are cellular_mix(S + n * golden), n >= 1.

constexpr uint64_t CELLULAR_GOLDEN = 0x9e3779b97f4a7c15ULL;

inline uint64_t cellular_mix(uint64_t Z)
{
   Z = (Z ^ (Z >> 30)) * 0xbf58476d1ce4e5b9ULL;
   Z = (Z ^ (Z >> 27)) * 0x94d049bb133111ebULL;
   return Z ^ (Z >> 31);
}

// Converts a hash to a uniform double in [0, 1).

inline double cellular_unit(uint64_t Hash)
{
   return double(Hash >> 11) * (1.0 / 9007199254740992.0);
}

inline uint64_t cellular_octave_seed(int64_t Seed, int Octave)
{
   return cellular_mix(uint64_t(Seed) + (uint64_t(Octave) + 1) * CELLULAR_GOLDEN);
}

inline uint64_t cellular_column_key(uint64_t Seed, int64_t I)
{
   return cellular_mix(Seed + uint64_t(I) * 0xd1b54a32d192ed03ULL);
}

inline uint64_t cellular_row_key(uint64_t ColumnKey, int64_t J)
{
   return cellular_mix(ColumnKey + uint64_t(J) * 0xaef17502108ef2d9ULL);
}

inline uint64_t cellular_cell_key(uint64_t Seed, int64_t I, int64_t J)
{
   return cellular_row_key(cellular_column_key(Seed, I), J);
}

// Output N (0-based) of the splitmix64 sequence seeded by Key.

inline double cellular_hash(uint64_t Key, int N)
{
   return cellular_unit(cellular_mix(Key + (uint64_t(N) + 1) * CELLULAR_GOLDEN));
}

// Positive modulo for periodic cell keys.

inline int64_t cellular_wrap(int64_t Index, int64_t Period)
{
   if (Period <= 0) return Index;
   const int64_t result = Index % Period;
   return (result < 0) ? result + Period : result;
}

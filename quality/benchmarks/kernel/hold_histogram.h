#ifndef BHARAT_HOLD_HISTOGRAM_H
#define BHARAT_HOLD_HISTOGRAM_H

#include <stdint.h>

/* Counts of times in nanoseconds. Below HOLD_EXACT each time has a place of its own, and above it
 * each doubling has HOLD_PARTS places, so what is read back is at most 1/8 too large. */
#define HOLD_EXACT 16U
#define HOLD_PARTS 8U
#define HOLD_PLACES (HOLD_EXACT + HOLD_PARTS * 36U) /* up to 18 minutes */

static inline uint32_t hold_place_of(uint64_t ns) {
  if (ns < HOLD_EXACT) return (uint32_t)ns;
  const uint32_t top = 63U - (uint32_t)__builtin_clzll(ns); /* 4 or more */
  const uint32_t place = HOLD_EXACT + (top - 4U) * HOLD_PARTS +
                         (uint32_t)((ns >> (top - 3U)) & (HOLD_PARTS - 1U));
  return place < HOLD_PLACES ? place : HOLD_PLACES - 1U;
}

/* The largest time that has this place */
static inline uint64_t hold_time_of(uint32_t place) {
  if (place < HOLD_EXACT) return place;
  const uint32_t top = 4U + (place - HOLD_EXACT) / HOLD_PARTS;
  return ((uint64_t)(HOLD_PARTS + (place - HOLD_EXACT) % HOLD_PARTS + 1U) << (top - 3U)) - 1U;
}

/* What `percent` of the counted times do not exceed. count: all of them together, not 0. */
static inline uint64_t hold_percentile(const uint64_t *counts, uint64_t count, uint32_t percent) {
  const uint64_t wanted = (count * percent + 99U) / 100U;
  uint64_t seen = counts[0];
  uint32_t place = 0U;
  while (seen < wanted && place + 1U < HOLD_PLACES) seen += counts[++place];
  return hold_time_of(place);
}

#endif

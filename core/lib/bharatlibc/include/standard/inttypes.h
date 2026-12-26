#ifndef BHARATLIBC_INTTYPES_H
#define BHARATLIBC_INTTYPES_H

#include <stdint.h>

#if __SIZEOF_LONG__ == 8
#define BH_PRI64 "l"
#else
#define BH_PRI64 "ll"
#endif

#define PRId8 "d"
#define PRId16 "d"
#define PRId32 "d"
#define PRId64 BH_PRI64 "d"
#define PRIdMAX "jd"
#define PRIdPTR "td"
#define PRIi8 "i"
#define PRIi16 "i"
#define PRIi32 "i"
#define PRIi64 BH_PRI64 "i"
#define PRIiMAX "ji"
#define PRIiPTR "ti"
#define PRIu8 "u"
#define PRIu16 "u"
#define PRIu32 "u"
#define PRIu64 BH_PRI64 "u"
#define PRIuMAX "ju"
#define PRIuPTR "zu"
#define PRIo8 "o"
#define PRIo16 "o"
#define PRIo32 "o"
#define PRIo64 BH_PRI64 "o"
#define PRIoMAX "jo"
#define PRIoPTR "zo"
#define PRIx8 "x"
#define PRIx16 "x"
#define PRIx32 "x"
#define PRIx64 BH_PRI64 "x"
#define PRIxMAX "jx"
#define PRIxPTR "zx"
#define PRIX8 "X"
#define PRIX16 "X"
#define PRIX32 "X"
#define PRIX64 BH_PRI64 "X"
#define PRIXMAX "jX"
#define PRIXPTR "zX"

#endif /* BHARATLIBC_INTTYPES_H */

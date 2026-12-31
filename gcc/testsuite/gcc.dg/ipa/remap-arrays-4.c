/* "#pragma loopopt remap" and "noremap": two heap arrays of records, each
   with functions of its own.  The first has "remap", the second "noremap":
   only the first is laid out again.  */
/* { dg-do run } */
/* { dg-options "-O2 -fremap-arrays -fno-ipa-icf -fdump-ipa-remap-arrays" } */

#include <stdlib.h>

#define RECORDS 100
#define MARGIN 10

#define ARRAY(x) \
static double *x; \
static void __attribute__ ((noinline)) \
fill_##x (double *g, int n) \
{ \
  for (int i = 0; i < 3 * n; i += 3) \
    { \
      g[i] = i; \
      g[i + 1] = 2.0 * i; \
      g[i + 2] = -1.0; \
    } \
} \
static double __attribute__ ((noinline)) \
sweep_##x (double *g, int n) \
{ \
  double sum = 0.0; \
  for (int i = 3; i < 3 * n; i += 3) \
    { \
      g[i] = g[i + 1] + g[i - 1]; \
      sum += g[i]; \
    } \
  return sum; \
}

ARRAY (first)
ARRAY (second)

int
main (void)
{
#pragma loopopt remap
  double *p = malloc ((RECORDS + 2 * MARGIN) * 3 * sizeof (double));
#pragma loopopt noremap
  double *q = malloc ((RECORDS + 2 * MARGIN) * 3 * sizeof (double));
  if (!p || !q)
    return 0;
  first = p + 3 * MARGIN;
  second = q + 3 * MARGIN;
  fill_first (first, RECORDS);
  fill_second (second, RECORDS);
  double expect = 0.0;
  for (int c = 1; c < RECORDS; c++)
    expect += 6.0 * c - 1.0;
  if (sweep_first (first, RECORDS) != expect
      || sweep_second (second, RECORDS) != expect)
    abort ();
  return 0;
}

/* { dg-final { scan-ipa-dump-times "120 records of 3 elements of 8 bytes" 1 "remap-arrays" } } */
/* { dg-final { scan-ipa-dump-times "left as it is by \"#pragma loopopt\"" 1 "remap-arrays" } } */

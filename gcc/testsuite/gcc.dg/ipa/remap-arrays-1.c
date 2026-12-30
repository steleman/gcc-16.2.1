/* A heap array of records of three doubles, with a margin of ten records
   in front, kept in a static pointer and walked by a function that is not
   inlined: it is laid out again, and the program computes what it did.  */
/* { dg-do run } */
/* { dg-options "-O2 -fremap-arrays -fdump-ipa-remap-arrays" } */

#include <stdlib.h>

#define RECORDS 100
#define MARGIN 10

static double *grid;

static void __attribute__ ((noinline))
fill (double *g, int n)
{
  for (int i = 0; i < 3 * n; i += 3)
    {
      g[i] = i;
      g[i + 1] = 2.0 * i;
      g[i + 2] = -1.0;
    }
}

static double __attribute__ ((noinline))
sweep (double *g, int n)
{
  double sum = 0.0;
  for (int i = 3; i < 3 * n; i += 3)
    {
      /* The third element of the record before.  */
      g[i] = g[i + 1] + g[i - 1];
      sum += g[i];
    }
  return sum;
}

int
main (void)
{
  double *p = malloc ((RECORDS + 2 * MARGIN) * 3 * sizeof (double));
  if (!p)
    return 0;
  grid = p + 3 * MARGIN;
  fill (grid, RECORDS);
  /* The margin in front is part of the array.  */
  grid[-3] = 5.0;
  grid[-1] = 7.0;
  double sum = sweep (grid, RECORDS);
  /* Each record but the first gets 2 * (3 * c) - 1.  */
  double expect = 0.0;
  for (int c = 1; c < RECORDS; c++)
    expect += 6.0 * c - 1.0;
  if (sum != expect || grid[-1] != 7.0 || grid[-3] != 5.0)
    abort ();
  free (grid - 3 * MARGIN);
  return 0;
}

/* { dg-final { scan-ipa-dump "120 records of 3 elements of 8 bytes" "remap-arrays" } } */

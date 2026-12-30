/* Two arrays that change places after every step are remapped together.  */
/* { dg-do run } */
/* { dg-options "-O2 -fremap-arrays -fdump-ipa-remap-arrays" } */

#include <stdlib.h>

#define RECORDS 64

static float *src, *dst;

static void __attribute__ ((noinline))
swap (void)
{
  float *t = src;
  src = dst;
  dst = t;
}

static void __attribute__ ((noinline))
step (float *s, float *d)
{
  for (int i = 0; i < 2 * RECORDS; i += 2)
    {
      d[i] = s[i + 1] + 1.0f;
      d[i + 1] = s[i];
    }
}

int
main (void)
{
  src = malloc (RECORDS * 2 * sizeof (float));
  dst = malloc (RECORDS * 2 * sizeof (float));
  if (!src || !dst)
    return 0;
  for (int i = 0; i < 2 * RECORDS; i += 2)
    {
      src[i] = i / 2;
      src[i + 1] = 100.0f;
    }
  for (int t = 0; t < 5; t++)
    {
      step (src, dst);
      swap ();
    }
  /* After five steps: the pair (a, b) became (b + 1, a) five times.  */
  for (int c = 0; c < RECORDS; c++)
    if (src[2 * c] != 103.0f || src[2 * c + 1] != c + 2.0f)
      abort ();
  free (src);
  free (dst);
  return 0;
}

/* { dg-final { scan-ipa-dump "2 allocation\\(s\\) of 512 bytes: 64 records of 2 elements of 4 bytes" "remap-arrays" } } */

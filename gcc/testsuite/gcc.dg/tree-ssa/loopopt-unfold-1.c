/* "#pragma loopopt unfold" and "nounfold": loop unfolding for one loop, for
   the loops of one function and for a region, without -floop-unfolding;
   and not for a loop that refuses, with it.  The loops are Fig. 6 of Song,
   Kavi and Cytron: two iterations make j the counter of two iterations
   before.  */
/* { dg-do compile } */
/* { dg-options "-O3 -fno-ipa-icf -fdump-tree-unfold-details" } */

#define LOOP(statement) \
  statement \
    { \
      a[i] = b[i] + b[j]; \
      c[i] = c[j] * b[i]; \
      j = i - wrap; \
      wrap = 1; \
      i++; \
    }

void
plain (double *restrict a, const double *restrict b, double *restrict c,
       int n, int j, int wrap)
{
  int i = 2;
  LOOP (for (; i < n;))
}

void
next_loop (double *restrict a, const double *restrict b, double *restrict c,
	   int n, int j, int wrap)
{
  int i = 2;
#pragma loopopt unfold
  LOOP (for (; i < n;))
}

#pragma loopopt unfold
void
next_function (double *restrict a, const double *restrict b,
	       double *restrict c, int n, int j, int wrap)
{
  int i = 2;
  LOOP (while (i < n))
}

#pragma loopopt push unfold
void
in_region (double *restrict a, const double *restrict b, double *restrict c,
	   int n, int j, int wrap)
{
  int i = 2;
  if (i < n)
    do
      LOOP ()
    while (i < n);
}

void
refused (double *restrict a, const double *restrict b, double *restrict c,
	 int n, int j, int wrap)
{
  int i = 2;
#pragma loopopt nounfold
  LOOP (for (; i < n;))
}
#pragma loopopt pop

void
after (double *restrict a, const double *restrict b, double *restrict c,
       int n, int j, int wrap)
{
  int i = 2;
  LOOP (for (; i < n;))
}

/* next_loop, next_function and in_region.  */
/* { dg-final { scan-tree-dump-times "loop unfolded: 2 iterations peeled" 3 "unfold" } } */

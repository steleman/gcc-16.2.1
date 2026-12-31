/* With -floop-unfolding, "#pragma loopopt nounfold" keeps a loop as it
   is.  */
/* { dg-do compile } */
/* { dg-options "-O3 -floop-unfolding -fno-ipa-icf -fdump-tree-unfold-details" } */

void
unfolded (double *restrict a, const double *restrict b, double *restrict c,
	  int n, int j, int wrap)
{
  for (int i = 2; i < n; i++)
    {
      a[i] = b[i] + b[j];
      c[i] = c[j] * b[i];
      j = i - wrap;
      wrap = 1;
    }
}

void
refused (double *restrict a, const double *restrict b, double *restrict c,
	 int n, int j, int wrap)
{
#pragma loopopt nounfold
  for (int i = 2; i < n; i++)
    {
      a[i] = b[i] + b[j];
      c[i] = c[j] * b[i];
      j = i - wrap;
      wrap = 1;
    }
}

/* { dg-final { scan-tree-dump-times "loop unfolded: 2 iterations peeled" 1 "unfold" } } */

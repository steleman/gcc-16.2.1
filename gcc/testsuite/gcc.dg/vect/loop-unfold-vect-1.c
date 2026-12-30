/* A loop that carries a chain of three values is a plain loop over two
   arrays once three iterations are done ahead of it: with -floop-unfolding
   it is vectorized.  */
/* { dg-do compile } */
/* { dg-require-effective-target vect_double } */
/* { dg-additional-options "-O3 -floop-unfolding -fdump-tree-vect-details" } */

void
chain (double *restrict a, const double *restrict b, int n,
       double s0, double s1, double s2, double v)
{
  for (int i = 0; i < n; i++)
    {
      a[i] = b[i] * s0;
      s0 = s1;
      s1 = s2;
      s2 = v;
    }
}

/* { dg-final { scan-tree-dump "vectorized 1 loops" "vect" } } */

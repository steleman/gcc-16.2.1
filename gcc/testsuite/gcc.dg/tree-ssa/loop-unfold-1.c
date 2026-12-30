/* -floop-unfolding: the number of iterations after which each variable
   that a loop carries is determined, and the peeling.  */
/* { dg-do compile } */
/* { dg-options "-O2 -floop-unfolding -fdump-tree-unfold-details" } */

/* j is i - 2 after two iterations, wrap is 1 after one.  */
void
carried_index (double *restrict a, const double *restrict b, int n, int j, int wrap)
{
  for (int i = 2; i < n; i++)
    {
      a[i] = b[i] + b[j];
      j = i - wrap;
      wrap = 1;
    }
}

/* Each takes the value of the next: three, two and one iterations.  */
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

/* k is assigned on one side of a test that is determined after two
   iterations, so k is after three.  */
void
conditional (double *restrict a, const double *restrict q, int n,
	     int k, int t, int z, int j, int d)
{
  for (int i = 1; i <= n; i++)
    {
      a[i] = q[i + k];
      if (!(t & 1))
	k = d;
      t = j + z;
      z = 2;
    }
}

/* A test on the counter is not one that becomes invariant: k is not
   determined, and nothing is peeled for it.  */
void
changing (double *restrict a, const double *restrict q, int n, int k, int d)
{
  for (int i = 1; i <= n; i++)
    {
      a[i] = q[i + k];
      if (i & 4)
	k = d;
    }
}

/* The square of the counter is not linear: p is not determined.  */
void
square (double *restrict a, const double *restrict q, int n, int p)
{
  for (int i = 1; i <= n; i++)
    {
      a[i] = q[p];
      p = i * i;
    }
}

/* A sum is never determined, and nothing is peeled for it.  */
double
sum (const double *b, int n)
{
  double s = 0;
  for (int i = 0; i < n; i++)
    s += b[i];
  return s;
}

/* { dg-final { scan-tree-dump-times "determined after 2 iterations" 3 "unfold" } } */
/* { dg-final { scan-tree-dump-times "determined after 3 iterations" 2 "unfold" } } */
/* { dg-final { scan-tree-dump-times "loop unfolded: 2 iterations peeled" 1 "unfold" } } */
/* { dg-final { scan-tree-dump-times "loop unfolded: 3 iterations peeled" 2 "unfold" } } */
/* { dg-final { scan-tree-dump-times "not determined" 3 "unfold" } } */
/* { dg-final { scan-tree-dump-times "loop unfolded" 3 "unfold" } } */

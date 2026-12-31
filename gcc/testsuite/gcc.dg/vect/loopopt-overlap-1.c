/* "#pragma loopopt overlap_checks(N)": the number of run-time tests for
   overlap that one loop may be given.  The loop needs more than the
   default allows; with 0 a loop that needs one test is left alone.  */
/* { dg-do compile } */
/* { dg-require-effective-target vect_double } */
/* { dg-additional-options "-fno-ipa-icf" } */

void
too_many (double *a, double *b, double *c, double *d, double *e, double *f,
	  double *g, double *h, int n)
{
  for (int i = 0; i < n; i++)
    {
      a[i] = b[i] + c[i];
      d[i] = e[i] * f[i];
      g[i] = h[i] - a[i];
    }
}

void
allowed (double *a, double *b, double *c, double *d, double *e, double *f,
	 double *g, double *h, int n)
{
#pragma loopopt overlap_checks(40)
  for (int i = 0; i < n; i++)
    {
      a[i] = b[i] + c[i];
      d[i] = e[i] * f[i];
      g[i] = h[i] - a[i];
    }
}

void
none (double *a, double *b, int n)
{
#pragma loopopt overlap_checks(0)
  for (int i = 0; i < n; i++)
    a[i] = b[i] + 1.0;
}

void
one (double *a, double *b, int n)
{
  for (int i = 0; i < n; i++)
    a[i] = b[i] + 1.0;
}

/* allowed and one.  */
/* { dg-final { scan-tree-dump-times "vectorized 1 loops" 2 "vect" } } */

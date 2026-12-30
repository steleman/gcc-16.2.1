/* A loop through nine pointers needs more tests for overlap at run time
   than the default allows; -fruntime-overlap-check= raises the limit, and 0 turns the tests off.  */
/* { dg-do compile } */
/* { dg-require-effective-target vect_double } */
/* { dg-additional-options "-O3 -fruntime-overlap-check=0 -fdump-tree-vect-details" } */

void
f (double *a, double *b, double *c, double *d, double *e,
   const double *p, const double *q, const double *r, const double *s, int n)
{
  for (int i = 0; i < n; i++)
    {
      a[i] = p[i] + q[i];
      b[i] = q[i] + r[i];
      c[i] = r[i] + s[i];
      d[i] = s[i] + p[i];
      e[i] = p[i] * r[i];
    }
}

/* { dg-final { scan-tree-dump "will not create alias checks" "vect" } } */
/* { dg-final { scan-tree-dump-not "vectorized 1 loops" "vect" } } */

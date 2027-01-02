/* A nest that is not interchanged gets no second version, and
   --param loop-interchange-max-overlap-checks=0 turns the test at run
   time off.  */
/* { dg-do compile } */
/* { dg-options "-O2 -floop-interchange -fno-tree-vectorize --param loop-interchange-max-overlap-checks=0 -fdump-tree-linterchange-details" } */

#define N 120

void
product (double *c, double *a, double *b)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      for (int k = 0; k < N; k++)
	c[i * N + j] += a[i * N + k] * b[k * N + j];
}

/* { dg-final { scan-tree-dump-not "is versioned" "linterchange" } } */
/* { dg-final { scan-tree-dump-not "is interchanged" "linterchange" } } */

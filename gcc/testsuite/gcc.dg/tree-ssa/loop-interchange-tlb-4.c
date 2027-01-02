/* The nest with a column of 4000 rows again, on a machine whose pages are
   2 MB: the column is on 15 of them, which a TLB holds, and the loops are
   left as they are.  Measured with such pages, the loops as they are were
   the faster at every size.  */
/* { dg-do compile } */
/* { dg-options "-O2 -floop-interchange --param loop-interchange-page-size=2097152 -fdump-tree-linterchange-details" } */
/* { dg-require-effective-target size32plus } */

#define N 4000
#define M 1000
double a[N][M], c[N][N];

void
syrk (void)
{
  for (int i = 0; i < N; i++)
    for (int k = 0; k < M; k++)
      for (int j = 0; j < N; j++)
	c[i][j] += a[i][k] * a[j][k];
}

/* { dg-final { scan-tree-dump "would make the inner loop a floating-point sum, and the loop touches only 15 pages" "linterchange" } } */
/* { dg-final { scan-tree-dump-not "is interchanged" "linterchange" } } */

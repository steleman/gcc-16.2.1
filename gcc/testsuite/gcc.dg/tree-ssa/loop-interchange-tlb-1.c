/* An interchange that would turn the inner loop into a floating-point sum
   in one place, which cannot be vectorized without reassociation, is
   refused if the inner loop as it is touches few pages: going down a
   column of 300 rows costs little, and the loop can be vectorized.  */
/* { dg-do compile } */
/* { dg-options "-O2 -floop-interchange -fdump-tree-linterchange-details" } */
/* { dg-require-effective-target size32plus } */

#define N 300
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

/* { dg-final { scan-tree-dump "would make the inner loop a floating-point sum, and the loop touches only 300 pages" "linterchange" } } */
/* { dg-final { scan-tree-dump-not "is interchanged" "linterchange" } } */

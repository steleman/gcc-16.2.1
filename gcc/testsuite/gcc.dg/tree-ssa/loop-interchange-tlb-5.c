/* A nest of 300 rows whose inner loop goes down a column of each of two
   arrays.  With one column such a nest is left as it is
   (loop-interchange-tlb-1.c); with two the inner loop as it is gains
   little from being vectorized, interchange measured faster at every
   size, and the loops are interchanged.  */
/* { dg-do compile } */
/* { dg-options "-O2 -floop-interchange -fdump-tree-linterchange-details" } */
/* { dg-require-effective-target size32plus } */

#define N 300
#define M 1000
double a[N][M], b[N][M], c[N][N];

void
syr2k (void)
{
  for (int i = 0; i < N; i++)
    for (int k = 0; k < M; k++)
      for (int j = 0; j < N; j++)
	c[i][j] += a[j][k] * b[i][k] + b[j][k] * a[i][k];
}

/* { dg-final { scan-tree-dump-times "Loop_pair<outer:., inner:.> is interchanged" 1 "linterchange" } } */
/* { dg-final { scan-tree-dump-not "would make the inner loop a floating-point sum" "linterchange" } } */

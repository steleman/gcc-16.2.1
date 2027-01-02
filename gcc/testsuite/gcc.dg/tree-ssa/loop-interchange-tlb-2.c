/* The same nest with a column of 4000 rows: every access of the inner
   loop is on another page, more pages than a TLB holds, and the loops are
   interchanged.  So they are for 300 rows with
   --param loop-interchange-tlb-entries=0.  */
/* { dg-do compile } */
/* { dg-options "-O2 -floop-interchange -fdump-tree-linterchange-details" } */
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

/* { dg-final { scan-tree-dump-times "Loop_pair<outer:., inner:.> is interchanged" 1 "linterchange" } } */

/* The nest of loop-interchange-tlb-1.c with the rule turned off: the
   loops are interchanged.  */
/* { dg-do compile } */
/* { dg-options "-O2 -floop-interchange --param loop-interchange-tlb-entries=0 -fdump-tree-linterchange-details" } */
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

/* { dg-final { scan-tree-dump-times "Loop_pair<outer:., inner:.> is interchanged" 1 "linterchange" } } */

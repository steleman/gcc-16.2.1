/* "#pragma loopopt interchange": loop interchange for one loop nest,
   without -floop-interchange.  The nests walk the arrays column by
   column.  */
/* { dg-do compile } */
/* { dg-options "-O2 -fno-ipa-icf -fdump-tree-linterchange-details" } */

#define N 1000
double a[N][N], b[N][N], c[N][N], d[N][N];

void
marked (void)
{
#pragma loopopt interchange
  for (int j = 0; j < N; j++)
    for (int i = 0; i < N; i++)
      c[i][j] = a[i][j] + b[i][j];
}

void
plain (void)
{
  for (int j = 0; j < N; j++)
    for (int i = 0; i < N; i++)
      d[i][j] = a[i][j] + b[i][j];
}

/* { dg-final { scan-tree-dump-times "Loop_pair<outer:., inner:.> is interchanged" 1 "linterchange" } } */

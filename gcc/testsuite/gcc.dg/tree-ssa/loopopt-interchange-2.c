/* With -floop-interchange, "#pragma loopopt nointerchange" keeps a loop
   nest as it is.  */
/* { dg-do compile } */
/* { dg-options "-O2 -floop-interchange -fno-ipa-icf -fdump-tree-linterchange-details" } */

#define N 1000
double a[N][N], b[N][N], c[N][N], d[N][N];

void
interchanged (void)
{
  for (int j = 0; j < N; j++)
    for (int i = 0; i < N; i++)
      c[i][j] = a[i][j] + b[i][j];
}

void
refused (void)
{
#pragma loopopt nointerchange
  for (int j = 0; j < N; j++)
    for (int i = 0; i < N; i++)
      d[i][j] = a[i][j] - b[i][j];
}

/* { dg-final { scan-tree-dump-times "Loop_pair<outer:., inner:.> is interchanged" 1 "linterchange" } } */

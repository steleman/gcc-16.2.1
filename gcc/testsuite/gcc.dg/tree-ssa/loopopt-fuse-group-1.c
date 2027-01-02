/* "#pragma loopopt fuse_group(N)": loop nests of one function that follow
   one another and have the same number are fused, without
   -flto-loop-fusion; first the outer loops, then the loops inside them.
   Nests with different numbers, and a nest with a number and one without,
   stay apart.  */
/* { dg-do run } */
/* { dg-options "-O2 -fno-tree-vectorize -fdump-tree-lfuse-details" } */
/* { dg-require-effective-target size32plus } */

#define N 200
double a[N][N], b[N][N], c[N][N], d[N][N], e[N][N];

__attribute__((noipa)) void
groups (void)
{
#pragma loopopt fuse_group(1)
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      a[i][j] = b[i][j] * 2.0 + 1.0;
#pragma loopopt fuse_group(1)
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      c[i][j] = a[i][j] * a[i][j];
#pragma loopopt fuse_group(2)
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      d[i][j] = c[i][j] + b[i][j];
  /* No number.  */
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      e[i][j] = d[i][j] - a[i][j];
}

/* The second nest reads the row below the one that the first has just
   written, so it must not run before the first has finished it.  */
__attribute__((noipa)) void
next_row (void)
{
#pragma loopopt fuse_group(3)
  for (int i = 0; i < N - 1; i++)
    for (int j = 0; j < N; j++)
      a[i][j] = b[i][j] + 3.0;
#pragma loopopt fuse_group(3)
  for (int i = 0; i < N - 1; i++)
    for (int j = 0; j < N; j++)
      c[i][j] = a[i + 1][j];
}

int
main (void)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      b[i][j] = ((i * 7 + j) % 13) / 8.0;
  groups ();
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      {
	double x = b[i][j] * 2.0 + 1.0;
	if (a[i][j] != x || c[i][j] != x * x || d[i][j] != x * x + b[i][j]
	    || e[i][j] != x * x + b[i][j] - x)
	  __builtin_abort ();
      }
  next_row ();
  for (int i = 0; i < N - 1; i++)
    for (int j = 0; j < N; j++)
      if (c[i][j] != (i + 1 < N - 1 ? b[i + 1][j] + 3.0
		      : b[i + 1][j] * 2.0 + 1.0))
	__builtin_abort ();
  return 0;
}

/* The outer loops of the first two nests, and then their inner loops.  */
/* { dg-final { scan-tree-dump-times "loops \[0-9\]+ and \[0-9\]+ fused" 2 "lfuse" } } */
/* { dg-final { scan-tree-dump "not in one fusion group with the next loop" "lfuse" } } */
/* { dg-final { scan-tree-dump "the next loop may depend on a later iteration" "lfuse" } } */

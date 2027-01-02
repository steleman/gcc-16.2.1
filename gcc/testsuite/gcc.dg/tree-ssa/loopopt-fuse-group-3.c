/* Loop nests of one fusion group that must stay apart although their
   arrays are apart: the first reads the row above the row that the second
   writes in the same iteration, through the same pointer.  Fused, it would
   read in iteration i what the second nest wrote in iteration i - 1.  */
/* { dg-do run } */
/* { dg-options "-O2 -fno-tree-vectorize -fdump-tree-lfuse-details" } */

#define N 24

__attribute__((noipa)) void
kernel (double *a, double *b, double *d)
{
#pragma loopopt fuse_group(1)
  for (long i = 1; i < N - 1; i++)
    for (long j = 1; j < N - 1; j++)
      d[i * N + j] = b[(i - 1) * N + j + 1] - a[(i + 1) * N + j] * 0.5;
#pragma loopopt fuse_group(1)
  for (long i = 1; i < N - 1; i++)
    for (long j = 1; j < N - 1; j++)
      b[i * N + j] = b[i * N + j + 1] - a[i * N + j] * 0.5;
}

__attribute__((noipa, optimize ("O0"))) void
reference (double *a, double *b, double *d)
{
  for (long i = 1; i < N - 1; i++)
    for (long j = 1; j < N - 1; j++)
      d[i * N + j] = b[(i - 1) * N + j + 1] - a[(i + 1) * N + j] * 0.5;
  for (long i = 1; i < N - 1; i++)
    for (long j = 1; j < N - 1; j++)
      b[i * N + j] = b[i * N + j + 1] - a[i * N + j] * 0.5;
}

static double x[2][3 * N * N];

int
main (void)
{
  for (int v = 0; v < 2; v++)
    for (int i = 0; i < 3 * N * N; i++)
      x[v][i] = ((i * 7) % 13) / 8.0;
  kernel (x[0], x[0] + N * N, x[0] + 2 * N * N);
  reference (x[1], x[1] + N * N, x[1] + 2 * N * N);
  for (int i = 0; i < 3 * N * N; i++)
    if (x[0][i] != x[1][i])
      __builtin_abort ();
  return 0;
}

/* { dg-final { scan-tree-dump-not "loops \[0-9\]+ and \[0-9\]+ fused" "lfuse" } } */
/* { dg-final { scan-tree-dump-not "are versioned" "lfuse" } } */

/* Loop nests of one fusion group inside another loop, with arrays reached
   through pointers.  The first two are fused behind a test at run time
   that stands inside the loop around them.  The third cannot be fused with
   them: its subscripts move with the loop around the nests, by a product
   that is computed after the first two nests, and the test in front of the
   first nest must not use it.  */
/* { dg-do run } */
/* { dg-options "-O2 -fno-tree-vectorize -fdump-tree-lfuse-details" } */

#define N 40

__attribute__((noipa)) void
kernel (double *a, double *b, double *c, double *d)
{
  for (long t = 0; t < 3; t++)
    {
#pragma loopopt fuse_group(1)
      for (long i = 1; i < N - 1; i++)
	for (long j = 1; j < N - 1; j++)
	  d[i * N + j] = a[i * N + j] - a[(i + 1) * N + j] * 0.5 + 1.0;
#pragma loopopt fuse_group(1)
      for (long i = 1; i < N - 1; i++)
	for (long j = 1; j < N - 1; j++)
	  b[i * N + j] = b[i * N + j - 1] + d[i * N + j] * 0.5 + 2.0;
#pragma loopopt fuse_group(1)
      for (long i = 1; i < N - 1; i++)
	for (long j = 1; j < N - 1; j++)
	  c[i * N + j + t * N]
	    = a[i * N + j + t * N] * d[(i + 1) * N + j + t * N] * 0.5 + 3.0;
    }
}

__attribute__((noipa, optimize ("O0"))) void
reference (double *a, double *b, double *c, double *d)
{
  for (long t = 0; t < 3; t++)
    {
      for (long i = 1; i < N - 1; i++)
	for (long j = 1; j < N - 1; j++)
	  d[i * N + j] = a[i * N + j] - a[(i + 1) * N + j] * 0.5 + 1.0;
      for (long i = 1; i < N - 1; i++)
	for (long j = 1; j < N - 1; j++)
	  b[i * N + j] = b[i * N + j - 1] + d[i * N + j] * 0.5 + 2.0;
      for (long i = 1; i < N - 1; i++)
	for (long j = 1; j < N - 1; j++)
	  c[i * N + j + t * N]
	    = a[i * N + j + t * N] * d[(i + 1) * N + j + t * N] * 0.5 + 3.0;
    }
}

static double x[2][6 * N * N];

int
main (void)
{
  /* Apart, and overlapping in three ways.  */
  static const long at[4][4] = { { 0, 1, 2, 3 }, { 0, 0, 1, 2 },
				 { 0, 1, 1, 2 }, { 2, 1, 0, 1 } };
  for (int w = 0; w < 4; w++)
    {
      for (int v = 0; v < 2; v++)
	for (int i = 0; i < 6 * N * N; i++)
	  x[v][i] = ((i * 7) % 13) / 8.0 + 0.125;
      kernel (x[0] + at[w][0] * N * N, x[0] + at[w][1] * N * N,
	      x[0] + at[w][2] * N * N + (w == 3 ? 8 : 0),
	      x[0] + at[w][3] * N * N);
      reference (x[1] + at[w][0] * N * N, x[1] + at[w][1] * N * N,
		 x[1] + at[w][2] * N * N + (w == 3 ? 8 : 0),
		 x[1] + at[w][3] * N * N);
      for (int i = 0; i < 6 * N * N; i++)
	if (x[0][i] != x[1][i])
	  __builtin_abort ();
    }
  return 0;
}

/* { dg-final { scan-tree-dump-times "2 loops from loop \[0-9\]+ on are versioned" 1 "lfuse" } } */
/* { dg-final { scan-tree-dump-times "loops \[0-9\]+ and \[0-9\]+ fused" 2 "lfuse" } } */

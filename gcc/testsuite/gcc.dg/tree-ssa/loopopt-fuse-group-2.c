/* "#pragma loopopt fuse_group(N)" for loop nests whose arrays are reached
   through pointers.  Nothing says that the arrays are apart, so the nests
   of the group get a second version each, and one test at run time in
   front of them all compares the ranges of addresses: the nests that are
   fused run if the arrays are apart, the copies if two of them overlap.
   The results are right either way.  */
/* { dg-do run } */
/* { dg-options "-O2 -fno-tree-vectorize -fdump-tree-lfuse-details" } */

#define N 100

__attribute__((noipa)) void
kernel (double *a, double *b, double *c, double *d)
{
#pragma loopopt fuse_group(1)
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      a[i * N + j] = b[i * N + j] * 2.0 + 1.0;
#pragma loopopt fuse_group(1)
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      c[i * N + j] = a[i * N + j] * a[i * N + j];
#pragma loopopt fuse_group(1)
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      d[i * N + j] = c[i * N + j] + b[i * N + j];
}

__attribute__((noipa, optimize ("O0"))) void
reference (double *a, double *b, double *c, double *d)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      a[i * N + j] = b[i * N + j] * 2.0 + 1.0;
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      c[i * N + j] = a[i * N + j] * a[i * N + j];
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      d[i * N + j] = c[i * N + j] + b[i * N + j];
}

static double buf[2][5 * N * N];

int
main (void)
{
  for (int which = 0; which < 6; which++)
    {
      double *p[2][4];
      for (int v = 0; v < 2; v++)
	{
	  for (int i = 0; i < 5 * N * N; i++)
	    buf[v][i] = ((i * 7) % 13) / 8.0;
	  /* Apart, or overlapping in one of five ways.  */
	  double *a = buf[v], *b = buf[v] + N * N, *c = buf[v] + 2 * N * N;
	  double *d = buf[v] + 3 * N * N;
	  if (which == 1)
	    c = a + N;
	  if (which == 2)
	    d = c + 5;
	  if (which == 3)
	    a = b;
	  if (which == 4)
	    d = a + N * N / 2;
	  if (which == 5)
	    c = b - N;
	  p[v][0] = a, p[v][1] = b, p[v][2] = c, p[v][3] = d;
	}
      kernel (p[0][0], p[0][1], p[0][2], p[0][3]);
      reference (p[1][0], p[1][1], p[1][2], p[1][3]);
      for (int i = 0; i < 5 * N * N; i++)
	if (buf[0][i] != buf[1][i])
	  __builtin_abort ();
    }
  return 0;
}

/* One test for the three nests, and four fusions: two of outer loops and
   two of the loops inside them.  */
/* { dg-final { scan-tree-dump-times "3 loops from loop \[0-9\]+ on are versioned: 6 pairs of arrays are tested" 1 "lfuse" } } */
/* { dg-final { scan-tree-dump-times "loops \[0-9\]+ and \[0-9\]+ fused" 4 "lfuse" } } */

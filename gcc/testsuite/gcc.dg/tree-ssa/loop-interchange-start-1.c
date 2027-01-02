/* A sum of the inner loop that starts from a value computed from what
   its element holds, "x[i][j] *= beta" in front of the loop.  The
   statements that compute the start go into the inner loop, where the
   start is taken in the first iteration, and the loops are interchanged:
   for declared arrays, and through pointers behind a test at run time.
   If the start is used for something else as well, the loops stay.  */
/* { dg-do run } */
/* { dg-options "-O2 -floop-interchange -fno-tree-vectorize -fdump-tree-linterchange-details" } */
/* { dg-require-effective-target size32plus } */

#define N 120
double ga[N][N], gb[N][N], gd[N][N], ge[N];

__attribute__((noipa)) void
arrays (double beta)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      {
	gd[i][j] *= beta;
	for (int k = 0; k < N; k++)
	  gd[i][j] += ga[i][k] * gb[k][j];
      }
}

__attribute__((noipa)) void
pointers (double *d, double *c, double *b, double beta)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      {
	d[i * N + j] *= beta;
	for (int k = 0; k < N; k++)
	  d[i * N + j] += c[i * N + k] * b[k * N + j];
      }
}

__attribute__((noipa)) void
two_uses (double *d, double *c, double *b, double beta, double *e)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      {
	double t = d[i * N + j] * beta;
	e[j] = t;
	d[i * N + j] = t;
	for (int k = 0; k < N; k++)
	  d[i * N + j] += c[i * N + k] * b[k * N + j];
      }
}

__attribute__((noipa, optimize ("O0"))) void
reference (double *d, double *c, double *b, double beta, double *e)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      {
	double t = d[i * N + j] * beta;
	if (e)
	  e[j] = t;
	d[i * N + j] = t;
	for (int k = 0; k < N; k++)
	  d[i * N + j] += c[i * N + k] * b[k * N + j];
      }
}

static double buf[2][4 * N * N], re[N];

int
main (void)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      {
	ga[i][j] = buf[1][i * N + j] = ((i * 7 + j) % 13) / 8.0;
	gb[i][j] = buf[1][N * N + i * N + j] = ((i + j * 3) % 11) / 4.0;
	gd[i][j] = buf[1][2 * N * N + i * N + j] = (i - j) / 16.0;
      }
  arrays (0.75);
  reference (buf[1] + 2 * N * N, buf[1], buf[1] + N * N, 0.75, 0);
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      if (gd[i][j] != buf[1][2 * N * N + i * N + j])
	__builtin_abort ();

  for (int which = 0; which < 6; which++)
    for (int two = 0; two < 2; two++)
      {
	double *p[2][3];
	for (int v = 0; v < 2; v++)
	  {
	    for (int i = 0; i < 4 * N * N; i++)
	      buf[v][i] = ((i * 7) % 13) / 1024.0;
	    /* Apart, or overlapping in one of five ways.  */
	    double *a = buf[v], *b = buf[v] + N * N, *c = buf[v] + 2 * N * N;
	    if (which == 1)
	      c = a + N * N / 2;
	    if (which == 2)
	      c = b + 5;
	    if (which == 3)
	      c = a;
	    if (which == 4)
	      a = c + 3;
	    if (which == 5)
	      b = c - N;
	    p[v][0] = c, p[v][1] = a, p[v][2] = b;
	  }
	if (two)
	  two_uses (p[0][0], p[0][1], p[0][2], 1.25, ge);
	else
	  pointers (p[0][0], p[0][1], p[0][2], 1.25);
	reference (p[1][0], p[1][1], p[1][2], 1.25, two ? re : 0);
	for (int i = 0; i < 4 * N * N; i++)
	  if (buf[0][i] != buf[1][i]
	      && !(buf[0][i] != buf[0][i] && buf[1][i] != buf[1][i]))
	    __builtin_abort ();
	if (two)
	  for (int i = 0; i < N; i++)
	    if (ge[i] != re[i] && !(ge[i] != ge[i] && re[i] != re[i]))
	      __builtin_abort ();
      }
  return 0;
}

/* The two that are taken, and the one with a test at run time.  */
/* { dg-final { scan-tree-dump-times "Loop_pair<outer:., inner:.> is interchanged" 2 "linterchange" } } */
/* { dg-final { scan-tree-dump-times "is versioned" 1 "linterchange" } } */

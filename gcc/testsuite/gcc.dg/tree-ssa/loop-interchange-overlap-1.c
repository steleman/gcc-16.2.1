/* A loop nest whose arrays are reached through pointers: nothing says
   that they are apart.  Its loops are interchanged in a version of the
   nest that runs if a test of the address ranges at run time finds them
   apart, and a copy of the nest as it was runs if they overlap.  The
   results are right either way.  */
/* { dg-do run } */
/* { dg-options "-O2 -floop-interchange -fno-tree-vectorize -fdump-tree-linterchange-details" } */

#define N 120

__attribute__((noipa)) void
product (double *c, double *a, double *b)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      for (int k = 0; k < N; k++)
	c[i * N + j] += a[i * N + k] * b[k * N + j];
}

/* The sum starts from a value that the outer loop stores.  */
__attribute__((noipa)) void
zero_then_add (double *c, double *a, double *b)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      {
	c[i * N + j] = 0;
	for (int k = 0; k < N; k++)
	  c[i * N + j] += a[i * N + k] * b[k * N + j];
      }
}

__attribute__((noipa, optimize ("O0"))) void
reference (double *c, double *a, double *b, int zero)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      {
	if (zero)
	  c[i * N + j] = 0;
	for (int k = 0; k < N; k++)
	  c[i * N + j] += a[i * N + k] * b[k * N + j];
      }
}

static double buf[2][4 * N * N];

int
main (void)
{
  for (int which = 0; which < 6; which++)
    for (int zero = 0; zero < 2; zero++)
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
	if (zero)
	  zero_then_add (p[0][0], p[0][1], p[0][2]);
	else
	  product (p[0][0], p[0][1], p[0][2]);
	reference (p[1][0], p[1][1], p[1][2], zero);
	for (int i = 0; i < 4 * N * N; i++)
	  if (buf[0][i] != buf[1][i]
	      && !(buf[0][i] != buf[0][i] && buf[1][i] != buf[1][i]))
	    __builtin_abort ();
      }
  return 0;
}

/* { dg-final { scan-tree-dump-times "is versioned: 2 pairs of arrays are tested for overlap" 2 "linterchange" } } */
/* { dg-final { scan-tree-dump-times "Loop_pair<outer:., inner:.> is interchanged" 2 "linterchange" } } */

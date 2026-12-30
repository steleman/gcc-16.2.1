/* -floop-unfolding does not change what the loops compute, for trip counts
   below, at and above the number of iterations peeled.  */
/* { dg-do run } */
/* { dg-options "-O3 -floop-unfolding" } */

extern void abort (void);

#define N 48

#define BODY \
  int w = 0; \
  for (int i = 1; i <= n; i++) \
    { \
      a[i] = p[x] + q[y + k]; \
      if (t & 1) \
	{ w = i - 1; b[i] = b[w] + c[z]; } \
      else \
	{ w = i; k = d; b[i] = b[w] + c[z]; } \
      t = j + z; z = 2; x = y; y = i + 1; \
    } \
  return w + k + t + x + y;

__attribute__ ((noipa)) int
unfolded (double *restrict a, double *restrict b, const double *restrict c,
	  const double *restrict p, const double *restrict q,
	  int n, int x, int y, int k, int t, int z, int j, int d)
{
  BODY
}

__attribute__ ((noipa, optimize ("O0"))) int
plain (double *restrict a, double *restrict b, const double *restrict c,
       const double *restrict p, const double *restrict q,
       int n, int x, int y, int k, int t, int z, int j, int d)
{
  BODY
}

static double a1[N + 2], b1[N + 2], a2[N + 2], b2[N + 2];
static double c[N + 8], p[N + 8], q[N + 8];

int
main (void)
{
  for (int i = 0; i < N + 8; i++)
    {
      c[i] = 1 + (i % 7) * 0.125;
      p[i] = i * 0.25;
      q[i] = 3.0 / (i + 1);
    }
  for (int n = 0; n <= N - 8; n++)
    for (int s = 0; s < 8; s++)
      {
	for (int i = 0; i < N + 2; i++)
	  {
	    a1[i] = a2[i] = i + s;
	    b1[i] = b2[i] = 100 - i * 1.5;
	  }
	int r1 = unfolded (a1, b1, c, p, q, n, s, s + 1, s % 4, s, s % 3,
			   s + n, 5);
	int r2 = plain (a2, b2, c, p, q, n, s, s + 1, s % 4, s, s % 3,
			s + n, 5);
	if (r1 != r2)
	  abort ();
	for (int i = 0; i < N + 2; i++)
	  if (a1[i] != a2[i] || b1[i] != b2[i])
	    abort ();
      }
  return 0;
}

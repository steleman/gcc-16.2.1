/* A floating-point sum of the innermost loop that is stored to an element
   of an array is interchanged without -fassociative-math: it is kept in
   its element in every iteration, and each element is summed in the order
   it was.  The results are the same to the last bit.  */
/* { dg-do run } */
/* { dg-options "-O2 -floop-interchange -fdump-tree-linterchange-details" } */
/* { dg-require-effective-target size32plus } */
/* { dg-skip-if "too big data segment" { visium-*-* } } */

#define N 200
double a[N][N], b[N][N], c[N][N], d[N][N], e[N][N], ref[N][N];

/* "c[i][j] += ...": the sum begins with what the element holds.  */
__attribute__((noipa)) void
plus_eq (void)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      for (int k = 0; k < N; k++)
	c[i][j] += a[i][k] * b[k][j];
}

/* The sum begins with a constant.  */
__attribute__((noipa)) void
zero_then_add (void)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      {
	d[i][j] = 0;
	for (int k = 0; k < N; k++)
	  d[i][j] += a[i][k] * b[k][j];
      }
}

__attribute__((noipa)) void
scalar_sum (void)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      {
	double s = 0;
	for (int k = 0; k < N; k++)
	  s += a[i][k] * b[k][j];
	e[i][j] = s;
      }
}

__attribute__((noipa, optimize ("O0"))) void
reference (void)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      {
	double s = 0;
	for (int k = 0; k < N; k++)
	  s += a[i][k] * b[k][j];
	ref[i][j] = s;
      }
}

int
main (void)
{
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      {
	a[i][j] = ((i * 7 + j) % 13) / 7.0;
	b[i][j] = ((i + j * 3) % 11) / 3.0;
      }
  plus_eq ();
  zero_then_add ();
  scalar_sum ();
  reference ();
  for (int i = 0; i < N; i++)
    for (int j = 0; j < N; j++)
      if (c[i][j] != ref[i][j] || d[i][j] != ref[i][j]
	  || e[i][j] != ref[i][j])
	__builtin_abort ();
  return 0;
}

/* { dg-final { scan-tree-dump-times "Loop_pair<outer:., inner:.> is interchanged" 3 "linterchange" } } */

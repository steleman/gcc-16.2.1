/* The nest of loop-interchange-11.c, in which a pointer may point into
   the array that the inner loop stores to.  It is interchanged behind a
   test at run time, and the results are right when the pointer does
   point into the array.  */
/* { dg-do run } */
/* { dg-options "-O2 -floop-interchange -fdump-tree-linterchange-details" } */
/* { dg-require-effective-target size20plus } */

#define M 256
int a[M][M], b[M][M], q[M], ra[M][M], rb[M][M], rq[M];

__attribute__((noipa)) void
simple_reduc_1 (int n, int *p)
{
  for (int j = 0; j < n; j++)
    {
      int sum = p[j];
      for (int i = 0; i < n; i++)
	{
	  sum = sum + b[i][j];
	  b[i][j] += a[i][j];
	}

      p[j] = sum;
    }
}

__attribute__((noipa, optimize ("O0"))) void
reference (int n, int *p)
{
  for (int j = 0; j < n; j++)
    {
      int sum = p[j];
      for (int i = 0; i < n; i++)
	{
	  sum = sum + rb[i][j];
	  rb[i][j] += ra[i][j];
	}

      p[j] = sum;
    }
}

int
main (void)
{
  for (int i = 0; i < M; i++)
    for (int j = 0; j < M; j++)
      {
	a[i][j] = ra[i][j] = i * 3 + j;
	b[i][j] = rb[i][j] = i - j;
      }
  /* Apart, and inside the array in two places.  */
  simple_reduc_1 (200, q);
  reference (200, rq);
  simple_reduc_1 (200, &b[5][7]);
  reference (200, &rb[5][7]);
  simple_reduc_1 (100, &b[0][0]);
  reference (100, &rb[0][0]);
  for (int i = 0; i < M; i++)
    for (int j = 0; j < M; j++)
      if (b[i][j] != rb[i][j] || q[j] != rq[j])
	__builtin_abort ();
  return 0;
}

/* { dg-final { scan-tree-dump-times "is versioned: 2 pairs of arrays are tested for overlap" 1 "linterchange" } } */
/* { dg-final { scan-tree-dump-times "Loop_pair<outer:., inner:.> is interchanged" 1 "linterchange" } } */

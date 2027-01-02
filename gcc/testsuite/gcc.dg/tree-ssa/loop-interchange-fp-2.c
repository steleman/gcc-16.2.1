/* A floating-point sum over the whole loop nest is added up in another
   order after interchange, so it still needs -fassociative-math.  */
/* { dg-do compile } */
/* { dg-options "-O2 -floop-interchange -fdump-tree-linterchange-details" } */

#define N 1000
double u[N][N];

double
whole_nest (void)
{
  double sum = 0;
  for (int j = 0; j < N; j++)
    for (int i = 0; i < N; i++)
      sum += u[i][j];
  return sum;
}

/* { dg-final { scan-tree-dump-not "is interchanged" "linterchange" } } */

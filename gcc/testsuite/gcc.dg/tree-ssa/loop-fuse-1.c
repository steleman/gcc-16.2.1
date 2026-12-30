/* Loops that follow one another and walk the same data in step are made
   one loop; loops that may not be are left.  */
/* { dg-do run } */
/* { dg-options "-O2 -fno-tree-vectorize -fno-tree-loop-distribute-patterns -flto-loop-fusion -fdump-tree-lfuse-details" } */

extern void abort (void);

struct node { float a; unsigned long state; };

/* Three loops over the states: two fusions.  */
static void __attribute__ ((noinline))
gates (struct node *p, int n, unsigned long m1, unsigned long m2)
{
  for (int i = 0; i < n; i++)
    if (p[i].state & m1)
      p[i].state ^= m2;
  for (int i = 0; i < n; i++)
    p[i].state ^= 1;
  for (int i = 0; i < n; i++)
    if ((p[i].state & m2) == m2)
      p[i].state ^= m1;
}

/* The second loop reads what a later iteration of the first writes: as
   one loop it would read the old value.  */
static void __attribute__ ((noinline))
shifted (unsigned long *a, unsigned long *b, int n)
{
  for (int i = 0; i < n; i++)
    a[i] = a[i] + 1;
  for (int i = 0; i < n; i++)
    b[i] = a[i + 1];
}

/* The first loop computes a value that is used after it.  */
static unsigned long __attribute__ ((noinline))
summed (unsigned long *a, int n)
{
  unsigned long sum = 0;
  for (int i = 0; i < n; i++)
    sum += a[i];
  for (int i = 0; i < n; i++)
    a[i] = sum;
  return sum;
}

/* The loops do not run the same number of times.  */
static void __attribute__ ((noinline))
unequal (unsigned long *a, int n)
{
  for (int i = 0; i < n; i++)
    a[i] += 1;
  for (int i = 0; i < n - 1; i++)
    a[i] += 2;
}

int
main (void)
{
  struct node p[8];
  unsigned long a[9], b[8];
  for (int i = 0; i < 8; i++)
    {
      p[i].a = 0;
      p[i].state = i;
    }
  gates (p, 8, 2, 4);
  /* By hand: s ^= (s & 2) ? 4 : 0; s ^= 1; s ^= ((s & 4) == 4) ? 2 : 0.  */
  for (int i = 0; i < 8; i++)
    {
      unsigned long s = i;
      if (s & 2)
	s ^= 4;
      s ^= 1;
      if ((s & 4) == 4)
	s ^= 2;
      if (p[i].state != s)
	abort ();
    }

  for (int i = 0; i < 9; i++)
    a[i] = 10 * i;
  shifted (a, b, 8);
  for (int i = 0; i < 7; i++)
    if (b[i] != 10 * (i + 1) + 1)
      abort ();
  if (b[7] != 80)
    abort ();

  for (int i = 0; i < 8; i++)
    a[i] = i;
  if (summed (a, 8) != 28 || a[0] != 28 || a[7] != 28)
    abort ();

  for (int i = 0; i < 8; i++)
    a[i] = 0;
  unequal (a, 8);
  if (a[0] != 3 || a[6] != 3 || a[7] != 1)
    abort ();
  return 0;
}

/* { dg-final { scan-tree-dump-times "loops \[0-9\]+ and \[0-9\]+ fused" 2 "lfuse" } } */
/* { dg-final { scan-tree-dump "may depend on a later iteration" "lfuse" } } */
/* { dg-final { scan-tree-dump "a value that it computes is used after it" "lfuse" } } */
/* { dg-final { scan-tree-dump "not the same number of iterations" "lfuse" } } */

/* A store under a condition, to memory that every iteration loads, in data
   that is not contiguous: with -fstore-loaded-memory the loop stores what
   it loaded where the condition is false, and can be vectorized.  */
/* { dg-do run { target { x86_64-*-* && avx2_runtime } } } */
/* { dg-additional-options "-O3 -mavx2 -fstore-loaded-memory -fdump-tree-vect-details" } */

extern void abort (void);

struct node { float a; unsigned long state; };

static void __attribute__ ((noinline))
flip (struct node *p, int n, unsigned long mask, unsigned long bit)
{
  for (int i = 0; i < n; i++)
    if ((p[i].state & mask) == mask)
      p[i].state ^= bit;
}

int
main (void)
{
  struct node p[64];
  for (int i = 0; i < 64; i++)
    {
      p[i].a = 1.0f;
      p[i].state = i;
    }
  flip (p, 64, 3, 16);
  for (int i = 0; i < 64; i++)
    {
      unsigned long s = i;
      if ((s & 3) == 3)
	s ^= 16;
      if (p[i].state != s || p[i].a != 1.0f)
	abort ();
    }
  return 0;
}

/* { dg-final { scan-tree-dump "loop vectorized" "vect" } } */

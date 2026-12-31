/* "#pragma loopopt unconditional_stores", for a loop and for a function:
   what -fstore-loaded-memory says, without the option.  */
/* { dg-do run { target { x86_64-*-* && avx2_runtime } } } */
/* { dg-additional-options "-O3 -mavx2 -fno-ipa-icf -fdump-tree-vect-details" } */

extern void abort (void);

struct node { float a; unsigned long state; };

static void __attribute__ ((noinline))
by_loop (struct node *p, int n, unsigned long mask, unsigned long bit)
{
#pragma loopopt unconditional_stores
  for (int i = 0; i < n; i++)
    if ((p[i].state & mask) == mask)
      p[i].state ^= bit;
}

#pragma loopopt unconditional_stores
static void __attribute__ ((noinline))
by_function (struct node *p, int n, unsigned long mask, unsigned long bit)
{
  for (int i = 0; i < n; i++)
    if ((p[i].state & mask) == mask)
      p[i].state ^= bit;
}

static void __attribute__ ((noinline))
plain (struct node *p, int n, unsigned long mask, unsigned long bit)
{
  for (int i = 0; i < n; i++)
    if ((p[i].state & mask) == mask)
      p[i].state ^= bit;
}

int
main (void)
{
  struct node p[64], q[64], r[64];
#pragma GCC novector
  for (int i = 0; i < 64; i++)
    {
      p[i].a = q[i].a = r[i].a = 1.0f;
      p[i].state = q[i].state = r[i].state = i;
    }
  by_loop (p, 64, 3, 16);
  by_function (q, 64, 3, 16);
  plain (r, 64, 3, 16);
#pragma GCC novector
  for (int i = 0; i < 64; i++)
    if (p[i].state != r[i].state || q[i].state != r[i].state
	|| p[i].a != 1.0f || q[i].a != 1.0f)
      abort ();
  return 0;
}

/* by_loop and by_function.  */
/* { dg-final { scan-tree-dump-times "vectorized 1 loops" 2 "vect" } } */

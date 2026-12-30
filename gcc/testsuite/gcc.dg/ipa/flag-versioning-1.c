/* A function with two loops, a test of a flag before each and a call that
   is only made when the flag is set, gets a version for the flag being
   unset, entered when it is.  A function that sets the flag between its
   loops gets none.  */
/* { dg-do run } */
/* { dg-options "-O2 -fno-inline -flto-loop-fusion -fdump-ipa-flag-versioning" } */

extern void abort (void);

static int tracing;
static int traced;

static void
trace (int what)
{
  traced += what;
}

static void
twice (int *p, int n)
{
  if (tracing)
    trace (1);
  for (int i = 0; i < n; i++)
    p[i] = i;
  if (tracing)
    trace (2);
  for (int i = 0; i < n; i++)
    p[i] += 1;
}

static void
sets (int *p, int n)
{
  if (tracing)
    trace (4);
  for (int i = 0; i < n; i++)
    p[i] += 10;
  tracing = 1;
  for (int i = 0; i < n; i++)
    p[i] += 100;
}

int
main (void)
{
  int a[16];
  /* The flag is unset: the version runs, and nothing is traced.  */
  twice (a, 16);
  if (a[0] != 1 || a[15] != 16 || traced != 0)
    abort ();
  /* It is set in here.  */
  sets (a, 16);
  if (a[0] != 111 || traced != 0)
    abort ();
  /* And now that it is set, the function as it was written runs.  */
  twice (a, 16);
  if (a[0] != 1 || traced != 3)
    abort ();
  return 0;
}

/* { dg-final { scan-ipa-dump "twice\[^:\]*: a version for tracing unset: 2 calls, 0 left" "flag-versioning" } } */
/* { dg-final { scan-ipa-dump "sets\[^:\]*: may set tracing" "flag-versioning" } } */
/* { dg-final { scan-ipa-dump-not "sets\[^:\]*: a version" "flag-versioning" } } */

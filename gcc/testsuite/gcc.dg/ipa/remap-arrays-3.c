/* Arrays that are left as they are.  */
/* { dg-do run } */
/* { dg-options "-O2 -fremap-arrays -fdump-ipa-remap-arrays" } */

#include <stdlib.h>
#include <string.h>

extern void abort (void);

double *visible;

static void __attribute__ ((noinline))
walk (double *g, int n)
{
  for (int i = 0; i < 2 * n; i += 2)
    g[i] = g[i + 1] + 1.0;
}

/* The pointer goes into a variable that other files can see.  */
static void __attribute__ ((noinline))
seen (void)
{
  double *p = malloc (1600);
  if (!p)
    return;
  visible = p;
  for (int i = 0; i < 200; i++)
    p[i] = i;
  walk (p, 100);
  if (p[0] != 2.0 || p[198] != 200.0)
    abort ();
}

/* The array is written by something that is not a store of an element.  */
static void __attribute__ ((noinline))
filled (void)
{
  double *p = malloc (800);
  if (!p)
    return;
  memset (p, 0, 800);
  walk (p, 50);
  if (p[0] != 1.0 || p[1] != 0.0)
    abort ();
  free (p);
}

/* The size is not known when the program is compiled.  */
static void __attribute__ ((noinline))
sized (int n)
{
  double *p = malloc (n * 2 * sizeof (double));
  if (!p)
    return;
  for (int i = 0; i < 2 * n; i++)
    p[i] = 3.0;
  walk (p, n);
  if (p[0] != 4.0)
    abort ();
  free (p);
}

/* The array is walked an element at a time: there are no records.  */
static void __attribute__ ((noinline))
plain (void)
{
  double *p = malloc (400);
  if (!p)
    return;
  for (int i = 0; i < 50; i++)
    p[i] = i;
  if (p[49] != 49.0)
    abort ();
  free (p);
}

int
main (int argc, char **argv)
{
  seen ();
  filled ();
  sized (argc + 20);
  plain ();
  return 0;
}

/* { dg-final { scan-ipa-dump-not "records of" "remap-arrays" } } */
/* { dg-final { scan-ipa-dump "a variable that others may see" "remap-arrays" } } */
/* { dg-final { scan-ipa-dump "the size of the allocation is not a constant" "remap-arrays" } } */

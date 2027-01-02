/* The diagnostics of "#pragma loopopt".  All are warnings: a pragma that
   is not understood is ignored.  */
/* { dg-do compile } */
/* { dg-options "-O2 -Wpragmas" } */

#pragma loopopt	/* { dg-warning "expected an item" } */
#pragma loopopt push	/* { dg-warning "expected an item" } */
#pragma loopopt pop	/* { dg-warning "without a matching 'push'" } */
#pragma loopopt vectorize	/* { dg-warning "unknown item 'vectorize'" } */
#pragma loopopt overlap_checks	/* { dg-warning "expected 'overlap_checks\\(N\\)'" } */
#pragma loopopt overlap_checks(many)	/* { dg-warning "expected 'overlap_checks\\(N\\)'" } */
#pragma loopopt unfold(2)	/* { dg-warning "'unfold' takes no argument" } */
#pragma loopopt overlap_checks(32	/* { dg-warning "expected an argument in parentheses" } */
#pragma loopopt 12	/* { dg-warning "expected an item" } */
#pragma loopopt push unfold
#pragma loopopt pop unfold	/* { dg-warning "expected nothing after 'pop'" } */
#pragma loopopt pop
#pragma loopopt push remap	/* { dg-warning "cannot be given with 'push'" } */

/* The items of Clang are accepted, and checked.  */
#pragma loopopt push split nosplit polyhedral nopolyhedral fuse_group(2) unroll_remainder(table) unroll_min_trip(32)
#pragma loopopt pop
#pragma loopopt unroll_remainder(ternary)	/* { dg-warning "expected 'unroll_remainder" } */
#pragma loopopt unroll_min_trip(0)	/* { dg-warning "expected 'unroll_min_trip" } */

int
no_loop (int x)
{
#pragma loopopt unfold	/* { dg-warning "is not followed by a loop in this function" } */
  return x + 1;
}

/* A macro is expanded.  */
#define HOW nounfold
void
macro (int *x, int n)
{
#pragma loopopt HOW
  for (int i = 0; i < n; i++)
    x[i]++;
}

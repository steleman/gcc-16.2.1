/* Fuse loops that follow one another.
   Copyright (C) 2026 Free Software Foundation, Inc.

This file is part of GCC.

GCC is free software; you can redistribute it and/or modify it under
the terms of the GNU General Public License as published by the Free
Software Foundation; either version 3, or (at your option) any later
version.

GCC is distributed in the hope that it will be useful, but WITHOUT ANY
WARRANTY; without even the implied warranty of MERCHANTABILITY or
FITNESS FOR A PARTICULAR PURPOSE.  See the GNU General Public License
for more details.

You should have received a copy of the GNU General Public License
along with GCC; see the file COPYING3.  If not see
<http://www.gnu.org/licenses/>.  */

/* Two innermost loops, the second entered from the exit of the first with
   nothing between them that cannot be done before the first, are made one
   loop if they run the same number of times: each iteration does an
   iteration of the first and then one of the second.  Data that both
   walk is then walked once.

   The form that is handled:

     P1:  ...                       preheader of the first loop
     H1:  phis                      its header
          ...
     E1:  if (more) -> H1 (perhaps through an empty latch), else -> B
     B:   ...                       computations, no join
     H2:  phis                      header of the second loop
          ...
     E2:  if (more) -> H2, else -> out

   What is in B goes to P1.  The second loop's phis go to H1.  E1 goes on
   into H2 without a test, and E2 goes back to H1.

   It is right if

   - nothing that the first loop computes is used after it, by the second
     loop or later;
   - what is in B can be done before the first loop: it does not use what
     the loop computes, and no memory that it reads or writes is touched
     by the loop;
   - for every pair of a store in one loop and a load or store in the
     other, either they are to the same address in each iteration (the
     same base, start and step, the step no smaller than what is
     accessed), or they cannot be to the same memory at all.  Then no
     iteration of the second loop depended on a later one of the first.

   This pass is part of -flto-loop-fusion.  It makes no judgement of
   profit.  */

#include "config.h"
#include "system.h"
#include "coretypes.h"
#include "backend.h"
#include "tree.h"
#include "gimple.h"
#include "tree-pass.h"
#include "ssa.h"
#include "cfgloop.h"
#include "cfghooks.h"
#include "cfganal.h"
#include "fold-const.h"
#include "gimple-iterator.h"
#include "gimple-pretty-print.h"
#include "tree-cfg.h"
#include "tree-cfgcleanup.h"
#include "tree-into-ssa.h"
#include "tree-ssa.h"
#include "tree-ssa-loop.h"
#include "tree-ssa-loop-niter.h"
#include "tree-scalar-evolution.h"
#include "tree-data-ref.h"
#include "tree-ssa-alias.h"
#include "tree-dfa.h"
#include "tree-eh.h"
#include "cgraph.h"
#include "stringpool.h"
#include "attribs.h"
#include "tree-chrec.h"
#include "gimplify.h"
#include "gimplify-me.h"
#include "cfgloopmanip.h"

namespace {

/* A loop in the form that is handled.  */

struct fuse_loop
{
  class loop *loop;
  basic_block header;
  basic_block exiting;		/* Where the test at the end is.  */
  edge exit;			/* Out of the loop.  */
  edge stay;			/* From EXITING back towards the header.  */
  edge latch;			/* Into the header from inside.  */
  edge entry;			/* Into the header from outside.  */
};

static bool
no (class loop *loop, const char *why)
{
  if (dump_file && (dump_flags & TDF_DETAILS))
    fprintf (dump_file, "loop-fuse: loop %d: %s\n", loop->num, why);
  return false;
}

/* Fills in FL for LOOP if it has the form.  */

static bool
analyze (class loop *loop, fuse_loop *fl)
{
  fl->loop = loop;
  fl->header = loop->header;
  fl->exit = single_exit (loop);
  if (!fl->exit || !loop->latch || EDGE_COUNT (loop->header->preds) != 2)
    return no (loop, "more than one exit or entry");
  fl->exiting = fl->exit->src;
  gcond *cond = safe_dyn_cast <gcond *> (*gsi_last_bb (fl->exiting));
  if (!cond || EDGE_COUNT (fl->exiting->succs) != 2)
    return no (loop, "the exit is not a test");
  fl->stay = (EDGE_SUCC (fl->exiting, 0) == fl->exit
	      ? EDGE_SUCC (fl->exiting, 1) : EDGE_SUCC (fl->exiting, 0));
  fl->latch = loop_latch_edge (loop);
  fl->entry = loop_preheader_edge (loop);
  /* The test is at the end: from it straight back to the header, or
     through an empty block.  */
  if (fl->stay != fl->latch
      && !(fl->stay->dest == loop->latch && single_pred_p (loop->latch)
	   && single_succ_p (loop->latch) && empty_block_p (loop->latch)
	   && !gimple_seq_empty_p (phi_nodes (loop->latch)) == false))
    return no (loop, "the test is not at the end");
  if ((fl->exit->flags | fl->stay->flags | fl->latch->flags
       | fl->entry->flags) & (EDGE_COMPLEX | EDGE_IRREDUCIBLE_LOOP))
    return no (loop, "unusual edges");
  return true;
}

/* The blocks from the exit of the first loop up to the header of the
   next, which is returned: a straight line with no join.  */

static class loop *
next_loop (const fuse_loop &first, vec<basic_block> *between)
{
  basic_block bb = first.exit->dest;
  for (int n = 0; n < 8; ++n)
    {
      if (bb->loop_father != loop_outer (first.loop)
	  && bb->loop_father->header == bb)
	return (loop_outer (bb->loop_father) == loop_outer (first.loop)
		? bb->loop_father : NULL);
      /* A phi with one argument for memory may be there, left by a pass
	 that wanted every value that leaves a loop to have one; a phi for
	 a value of the loop makes the value live after it.  */
      bool only_memory_phis = true;
      for (gphi_iterator gsi = gsi_start_phis (bb); !gsi_end_p (gsi);
	   gsi_next (&gsi))
	only_memory_phis &= virtual_operand_p (gimple_phi_result (gsi.phi ()));
      if (bb->loop_father != loop_outer (first.loop)
	  || !single_pred_p (bb) || !single_succ_p (bb)
	  || !only_memory_phis
	  || (single_succ_edge (bb)->flags & EDGE_COMPLEX))
	{
	  if (dump_file && (dump_flags & TDF_DETAILS))
	    fprintf (dump_file, "loop-fuse: loop %d: block %d after it is "
		     "not a straight line (%d preds, %d succs)\n",
		     first.loop->num, bb->index, EDGE_COUNT (bb->preds),
		     EDGE_COUNT (bb->succs));
	  return NULL;
	}
      between->safe_push (bb);
      bb = single_succ (bb);
    }
  return NULL;
}

/* Is any value that LOOP computes used outside it?  */

static bool
has_live_out (class loop *loop)
{
  basic_block *bbs = get_loop_body (loop);
  bool live = false;
  for (unsigned i = 0; i < loop->num_nodes && !live; ++i)
    {
      auto check = [&] (tree name)
	{
	  if (!name || TREE_CODE (name) != SSA_NAME
	      || virtual_operand_p (name))
	    return;
	  use_operand_p use_p;
	  imm_use_iterator iter;
	  FOR_EACH_IMM_USE_FAST (use_p, iter, name)
	    {
	      gimple *use = USE_STMT (use_p);
	      if (!is_gimple_debug (use)
		  && !flow_bb_inside_loop_p (loop, gimple_bb (use)))
		live = true;
	    }
	};
      for (gphi_iterator gsi = gsi_start_phis (bbs[i]); !gsi_end_p (gsi);
	   gsi_next (&gsi))
	check (gimple_phi_result (gsi.phi ()));
      for (gimple_stmt_iterator gsi = gsi_start_bb (bbs[i]); !gsi_end_p (gsi);
	   gsi_next (&gsi))
	{
	  ssa_op_iter it;
	  tree def;
	  FOR_EACH_SSA_TREE_OPERAND (def, gsi_stmt (gsi), it, SSA_OP_DEF)
	    check (def);
	}
    }
  free (bbs);
  return live;
}

/* The statements of LOOP that read or write memory.  False if one of them
   is not a plain load or store.  */

static bool
memory_statements (class loop *loop, vec<gimple *> *stmts)
{
  basic_block *bbs = get_loop_body (loop);
  bool ok = true;
  for (unsigned i = 0; i < loop->num_nodes && ok; ++i)
    for (gimple_stmt_iterator gsi = gsi_start_bb (bbs[i]); !gsi_end_p (gsi);
	 gsi_next (&gsi))
      {
	gimple *stmt = gsi_stmt (gsi);
	if (is_gimple_debug (stmt) || !gimple_vuse (stmt))
	  continue;
	if (!gimple_assign_single_p (stmt)
	    || gimple_has_volatile_ops (stmt)
	    || stmt_could_throw_p (cfun, stmt))
	  {
	    ok = false;
	    break;
	  }
	stmts->safe_push (stmt);
      }
  free (bbs);
  return ok;
}

/* Can what is in the blocks BETWEEN be done before LOOP, whose memory
   statements are MEMS?  */

static bool
can_hoist (const vec<basic_block> &between, class loop *loop,
	   const vec<gimple *> &mems)
{
  for (basic_block bb : between)
    for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);
	 gsi_next (&gsi))
      {
	gimple *stmt = gsi_stmt (gsi);
	if (is_gimple_debug (stmt) || gimple_code (stmt) == GIMPLE_LABEL
	    || gimple_code (stmt) == GIMPLE_PREDICT)
	  continue;
	if (!is_gimple_assign (stmt) || gimple_has_volatile_ops (stmt)
	    || stmt_could_throw_p (cfun, stmt))
	  return false;
	/* It does not use what the loop computes.  */
	ssa_op_iter it;
	tree use;
	FOR_EACH_SSA_TREE_OPERAND (use, stmt, it, SSA_OP_USE)
	  {
	    basic_block def_bb = gimple_bb (SSA_NAME_DEF_STMT (use));
	    if (def_bb && flow_bb_inside_loop_p (loop, def_bb))
	      return false;
	  }
	if (!gimple_vuse (stmt))
	  continue;
	/* And the loop does not touch the memory that it reads or
	   writes.  */
	if (!gimple_assign_single_p (stmt))
	  return false;
	if (gimple_vdef (stmt))
	  {
	    tree lhs = gimple_assign_lhs (stmt);
	    for (gimple *m : mems)
	      if (ref_maybe_used_by_stmt_p (m, lhs)
		  || stmt_may_clobber_ref_p (m, lhs))
		return false;
	  }
	else
	  {
	    tree rhs = gimple_assign_rhs1 (stmt);
	    for (gimple *m : mems)
	      if (gimple_vdef (m) && stmt_may_clobber_ref_p (m, rhs))
		return false;
	  }
      }
  return true;
}

/* The memory that STMT, a load or a store, accesses.  */

static tree
memory_ref (gimple *stmt)
{
  return (gimple_vdef (stmt) ? gimple_assign_lhs (stmt)
	  : gimple_assign_rhs1 (stmt));
}

/* Arrays that a test at run time has found to be apart.

   Two loops whose arrays are reached through pointers can be fused only if
   a store through one pointer is not a store to what another points to,
   and that is not known.  Where the ranges of addresses that the loops use
   of each array can be computed in front of them, the loops get a second
   version, in front of which a test compares the ranges; the version for
   arrays that are apart is the one that is fused, and the other runs if
   two of them overlap.  What the test found holds for the loops inside the
   fused loop as well, so it is kept here: HEADER is the header of the
   loop that it holds in.  */

struct apart_pair
{
  basic_block header;
  tree a, b;
};

static vec<apart_pair> known_apart;

/* The headers of the loops that run if arrays overlap: the copies, which
   stay as they are.  */

static vec<basic_block> kept_apart;

/* Is LOOP such a copy, or inside one?  */

static bool
kept_apart_p (class loop *loop)
{
  for (; loop && loop->num; loop = loop_outer (loop))
    if (kept_apart.contains (loop->header))
      return true;
  return false;
}

/* An array that is to be tested, and the pairs that are.  */

struct fuse_range
{
  tree base;
  tree low, high;
};

/* Are the arrays BASE_A and BASE_B known to be apart in LOOP?  */

static bool
bases_known_apart (class loop *loop, tree base_a, tree base_b)
{
  for (; loop && loop->num; loop = loop_outer (loop))
    for (const apart_pair &p : known_apart)
      if (p.header == loop->header
	  && ((operand_equal_p (p.a, base_a, 0)
	       && operand_equal_p (p.b, base_b, 0))
	      || (operand_equal_p (p.a, base_b, 0)
		  && operand_equal_p (p.b, base_a, 0))))
	return true;
  return false;
}

/* Are A and B, both in a loop inside which a test at run time holds, in
   arrays that the test found to be apart?  */

static bool
apart_by_test (gimple *a, gimple *b)
{
  if (known_apart.is_empty ())
    return false;
  class loop *la = gimple_bb (a)->loop_father;
  class loop *lb = gimple_bb (b)->loop_father;
  for (class loop *nest = la; nest && nest->num; nest = loop_outer (nest))
    {
      if (nest != lb && !flow_loop_nested_p (nest, lb))
	continue;
      tree base_a, base_b, low, high;
      if (loop_nest_ref_range (memory_ref (a), a, nest, &base_a, &low, &high)
	  && loop_nest_ref_range (memory_ref (b), b, nest, &base_b, &low,
				  &high)
	  && bases_known_apart (nest, base_a, base_b))
	return true;
    }
  return false;
}

/* EV as it is in the first iteration of NEST: without what NEST adds in
   each iteration, and with what the loops inside NEST add.  NULL_TREE if
   it is not of that form.  */

static tree
row_of_first_iteration (tree ev, class loop *nest)
{
  if (TREE_CODE (ev) != POLYNOMIAL_CHREC)
    return ev;
  if (CHREC_VARIABLE (ev) == (unsigned) nest->num)
    return tree_contains_chrecs (CHREC_LEFT (ev), NULL)
	   ? NULL_TREE : CHREC_LEFT (ev);
  if (TREE_CODE (CHREC_RIGHT (ev)) != INTEGER_CST
      || !flow_loop_nested_p (nest, get_chrec_loop (ev)))
    return NULL_TREE;
  tree left = row_of_first_iteration (CHREC_LEFT (ev), nest);
  return left ? build_polynomial_chrec (CHREC_VARIABLE (ev), left,
					CHREC_RIGHT (ev)) : NULL_TREE;
}

/* REF in STMT, in the loop nest NEST, is through a pointer that moves by
   the constant *STEP in each iteration of NEST.  Gives in *BASE, *LOW and
   *HIGH what the first iteration of NEST, with the loops inside it, uses
   through it: the bytes from *BASE + *LOW up to *BASE + *HIGH.  */

static bool
row_through_pointer (tree ref, gimple *stmt, class loop *nest, tree *base,
		     tree *step, HOST_WIDE_INT *low, HOST_WIDE_INT *high)
{
  tree mem = ref;
  while (handled_component_p (mem))
    mem = TREE_OPERAND (mem, 0);
  if (TREE_CODE (mem) != MEM_REF)
    return false;
  tree size = TYPE_SIZE_UNIT (TREE_TYPE (mem));
  if (!size || !tree_fits_shwi_p (size)
      || !tree_fits_shwi_p (TREE_OPERAND (mem, 1)))
    return false;
  class loop *loop = gimple_bb (stmt)->loop_father;
  tree ev = analyze_scalar_evolution (loop, TREE_OPERAND (mem, 0));
  ev = instantiate_scev (loop_preheader_edge (nest), loop, ev);
  if (ev == chrec_dont_know || chrec_contains_undetermined (ev)
      || !tree_contains_chrecs (ev, NULL))
    return false;
  *step = evolution_part_in_loop_num (ev, nest->num);
  if (!*step || TREE_CODE (*step) != INTEGER_CST || integer_zerop (*step)
      || !tree_fits_shwi_p (*step))
    return false;
  tree row = row_of_first_iteration (ev, nest);
  tree first, last, base_first, base_last, off_first, off_last;
  if (!row || !loop_nest_chrec_bounds (row, nest, &first, &last))
    return false;
  split_constant_offset (first, &base_first, &off_first);
  split_constant_offset (last, &base_last, &off_last);
  STRIP_NOPS (base_first);
  STRIP_NOPS (base_last);
  if (!operand_equal_p (base_first, base_last, 0)
      || !tree_fits_shwi_p (off_first) || !tree_fits_shwi_p (off_last))
    return false;
  *base = base_first;
  HOST_WIDE_INT memoff = tree_to_shwi (TREE_OPERAND (mem, 1));
  *low = tree_to_shwi (off_first) + memoff;
  *high = tree_to_shwi (off_last) + memoff + tree_to_shwi (size);
  return true;
}

/* Do A in LA and B in LB go to the same address in each iteration, or
   never to the same memory?  */

static bool
independent_or_in_step (gimple *a, class loop *la, gimple *b, class loop *lb)
{
  tree ra = memory_ref (a), rb = memory_ref (b);
  data_reference_p da
    = create_data_ref (loop_preheader_edge (la), la, ra, a,
		       !gimple_vdef (a), false);
  data_reference_p db
    = create_data_ref (loop_preheader_edge (lb), lb, rb, b,
		       !gimple_vdef (b), false);
  bool ok = false;
  if (DR_BASE_ADDRESS (da) && DR_BASE_ADDRESS (db)
      && DR_OFFSET (da) && DR_OFFSET (db) && DR_INIT (da) && DR_INIT (db)
      && DR_STEP (da) && DR_STEP (db)
      && operand_equal_p (DR_BASE_ADDRESS (da), DR_BASE_ADDRESS (db), 0)
      && operand_equal_p (DR_OFFSET (da), DR_OFFSET (db), 0)
      && operand_equal_p (DR_INIT (da), DR_INIT (db), 0)
      && operand_equal_p (DR_STEP (da), DR_STEP (db), 0)
      && tree_fits_shwi_p (DR_STEP (da)) && !integer_zerop (DR_STEP (da))
      && tree_fits_uhwi_p (TYPE_SIZE_UNIT (TREE_TYPE (ra)))
      && tree_fits_uhwi_p (TYPE_SIZE_UNIT (TREE_TYPE (rb))))
    {
      unsigned HOST_WIDE_INT step = absu_hwi (tree_to_shwi (DR_STEP (da)));
      ok = (tree_to_uhwi (TYPE_SIZE_UNIT (TREE_TYPE (ra))) <= step
	    && tree_to_uhwi (TYPE_SIZE_UNIT (TREE_TYPE (rb))) <= step);
    }
  if (!ok)
    ok = !refs_may_alias_p (ra, rb);
  if (!ok)
    ok = apart_by_test (a, b);
  free_data_ref (da);
  free_data_ref (db);
  return ok;
}

/* For loops that have loops inside them.  Do A in LA and B in LB go, in
   each iteration of LA and LB, to a part of one array that no other
   iteration goes to, or never to the same memory?  The part is a
   subscript: the same one of the same declared array in both, a function
   of the counter of LA and of LB alone that is the same in both, as the
   row "i" of "x[i][j]" is.  */

static bool
independent_or_in_same_row (gimple *a, class loop *la, gimple *b,
			    class loop *lb)
{
  tree ra = memory_ref (a), rb = memory_ref (b);
  if (!refs_may_alias_p (ra, rb))
    return true;
  data_reference_p da
    = create_data_ref (loop_preheader_edge (la), loop_containing_stmt (a),
		       ra, a, !gimple_vdef (a), false);
  data_reference_p db
    = create_data_ref (loop_preheader_edge (lb), loop_containing_stmt (b),
		       rb, b, !gimple_vdef (b), false);
  bool ok = false;
  if (DR_BASE_OBJECT (da) && DR_BASE_OBJECT (db)
      /* A declared array: the analysis writes it as MEM[&array].  */
      && (DECL_P (DR_BASE_OBJECT (da))
	  || (TREE_CODE (DR_BASE_OBJECT (da)) == MEM_REF
	      && TREE_CODE (TREE_OPERAND (DR_BASE_OBJECT (da), 0)) == ADDR_EXPR
	      && DECL_P (TREE_OPERAND (TREE_OPERAND (DR_BASE_OBJECT (da), 0),
				       0))
	      && integer_zerop (TREE_OPERAND (DR_BASE_OBJECT (da), 1))))
      && operand_equal_p (DR_BASE_OBJECT (da), DR_BASE_OBJECT (db), 0)
      && DR_NUM_DIMENSIONS (da) == DR_NUM_DIMENSIONS (db))
    for (unsigned i = 0; i < DR_NUM_DIMENSIONS (da) && !ok; ++i)
      {
	tree fa = DR_ACCESS_FN (da, i), fb = DR_ACCESS_FN (db, i);
	ok = (TREE_CODE (fa) == POLYNOMIAL_CHREC
	      && TREE_CODE (fb) == POLYNOMIAL_CHREC
	      && CHREC_VARIABLE (fa) == (unsigned) la->num
	      && CHREC_VARIABLE (fb) == (unsigned) lb->num
	      && TREE_CODE (CHREC_LEFT (fa)) == INTEGER_CST
	      && TREE_CODE (CHREC_RIGHT (fa)) == INTEGER_CST
	      && !integer_zerop (CHREC_RIGHT (fa))
	      && operand_equal_p (CHREC_LEFT (fa), CHREC_LEFT (fb), 0)
	      && operand_equal_p (CHREC_RIGHT (fa), CHREC_RIGHT (fb), 0));
      }
  free_data_ref (da);
  free_data_ref (db);

  /* Or through one pointer to the same row: what the loops inside use of
     the row of A and of the row of B fits between two rows.  */
  tree base_a, base_b, step_a, step_b;
  HOST_WIDE_INT low_a, high_a, low_b, high_b;
  if (!ok
      && row_through_pointer (ra, a, la, &base_a, &step_a, &low_a, &high_a)
      && row_through_pointer (rb, b, lb, &base_b, &step_b, &low_b, &high_b)
      && operand_equal_p (base_a, base_b, 0)
      && tree_int_cst_equal (step_a, step_b)
      && tree_to_shwi (step_a) > 0
      && MAX (high_a, high_b) - MIN (low_a, low_b) <= tree_to_shwi (step_a))
    ok = true;
  return ok;
}

/* A in L1 and B in L2 may be to the same memory.  If they are in different
   arrays whose ranges of addresses in the two loops can be computed, notes
   the two arrays in RANGES and the pair in PAIRS, for a test at run time,
   and returns true.  */

static bool
record_fuse_test (gimple *a, class loop *l1, gimple *b, class loop *l2,
		  vec<fuse_range> *ranges,
		  vec<std::pair<unsigned, unsigned> > *pairs)
{
  if (!ranges || param_loop_interchange_max_overlap_checks == 0)
    return false;
  fuse_range r[2];
  if (!loop_nest_ref_range (memory_ref (a), a, l1, &r[0].base, &r[0].low,
			    &r[0].high)
      || !loop_nest_ref_range (memory_ref (b), b, l2, &r[1].base, &r[1].low,
			       &r[1].high)
      || operand_equal_p (r[0].base, r[1].base, 0))
    return false;
  /* A test that was made for these loops already.  */
  if (bases_known_apart (l1, r[0].base, r[1].base))
    return true;
  unsigned idx[2];
  for (int k = 0; k < 2; ++k)
    {
      unsigned i;
      for (i = 0; i < ranges->length (); ++i)
	if (operand_equal_p ((*ranges)[i].base, r[k].base, 0))
	  break;
      if (i == ranges->length ())
	ranges->safe_push (r[k]);
      else
	{
	  (*ranges)[i].low = fold_build2 (MIN_EXPR, ptr_type_node,
					  (*ranges)[i].low, r[k].low);
	  (*ranges)[i].high = fold_build2 (MAX_EXPR, ptr_type_node,
					   (*ranges)[i].high, r[k].high);
	}
      idx[k] = i;
    }
  std::pair<unsigned, unsigned> pair (MIN (idx[0], idx[1]),
				      MAX (idx[0], idx[1]));
  if (!pairs->contains (pair))
    {
      if (pairs->length ()
	  >= (unsigned) param_loop_interchange_max_overlap_checks)
	return false;
      pairs->safe_push (pair);
    }
  return true;
}

/* The group that "#pragma loopopt fuse_group(N)" gave LOOP or a loop
   around it, plus one; 0 if none.  */

static unsigned
fuse_group (class loop *loop)
{
  for (; loop && loop->num; loop = loop_outer (loop))
    if (unsigned group = LOOPOPT_FUSE_GROUP (loop->loopopt))
      return group;
  return 0;
}

/* May FIRST and SECOND be fused, with BETWEEN between them?  If that
   takes arrays to be apart that are not known to be, they are put into
   RANGES and PAIRS for a test at run time.  */

static bool
can_fuse (const fuse_loop &first, const fuse_loop &second,
	  const vec<basic_block> &between, vec<fuse_range> *ranges,
	  vec<std::pair<unsigned, unsigned> > *pairs)
{
  class loop *l1 = first.loop, *l2 = second.loop;
  if (second.entry->src != (between.is_empty () ? first.exit->dest
			    : between.last ())
      && second.entry != first.exit)
    return no (l1, "the next loop is not entered from here");
  if (!single_succ_p (first.entry->src))
    return no (l1, "no simple block before the loop");

  /* The same number of times.  */
  tree n1 = number_of_latch_executions (l1);
  tree n2 = number_of_latch_executions (l2);
  if (n1 == chrec_dont_know || n2 == chrec_dont_know
      || chrec_contains_undetermined (n1) || !operand_equal_p (n1, n2, 0))
    return no (l1, "not the same number of iterations as the next loop");

  if (has_live_out (l1))
    return no (l1, "a value that it computes is used after it");

  auto_vec<gimple *> m1, m2;
  if (!memory_statements (l1, &m1) || !memory_statements (l2, &m2))
    return no (l1, "a statement that is not a plain load or store");
  if (!can_hoist (between, l1, m1))
    return no (l1, "what follows it cannot be done before it");

  /* What the second loop's phis start with is there before the first.  */
  for (gphi_iterator gsi = gsi_start_phis (second.header); !gsi_end_p (gsi);
       gsi_next (&gsi))
    {
      tree init = PHI_ARG_DEF_FROM_EDGE (gsi.phi (), second.entry);
      if (virtual_operand_p (gimple_phi_result (gsi.phi ())))
	continue;
      if (TREE_CODE (init) == SSA_NAME)
	{
	  basic_block def_bb = gimple_bb (SSA_NAME_DEF_STMT (init));
	  if (def_bb && flow_bb_inside_loop_p (l1, def_bb))
	    return no (l1, "the next loop starts with a value from it");
	}
    }

  bool nests = l1->inner || l2->inner;
  for (gimple *a : m1)
    for (gimple *b : m2)
      if ((gimple_vdef (a) || gimple_vdef (b))
	  && !(nests ? independent_or_in_same_row (a, l1, b, l2)
	       : independent_or_in_step (a, l1, b, l2))
	  && !record_fuse_test (a, l1, b, l2, ranges, pairs))
	return no (l1, "the next loop may depend on a later iteration");
  return true;
}

/* Makes FIRST and SECOND one loop.  */

static void
fuse (const fuse_loop &first, const fuse_loop &second,
      const vec<basic_block> &between)
{
  basic_block h1 = first.header, h2 = second.header;
  basic_block before = first.entry->src;

  /* What the phis of the first header get from the end of an
     iteration.  */
  auto_vec<std::pair<gphi *, tree> > latch_args;
  for (gphi_iterator gsi = gsi_start_phis (h1); !gsi_end_p (gsi);)
    {
      gphi *phi = gsi.phi ();
      if (virtual_operand_p (gimple_phi_result (phi)))
	{
	  /* Memory is renamed afterwards.  */
	  remove_phi_node (&gsi, false);
	  continue;
	}
      latch_args.safe_push (std::make_pair
			    (phi, PHI_ARG_DEF_FROM_EDGE (phi, first.latch)));
      gsi_next (&gsi);
    }

  /* The phis of the second header move to the first.  A counter that
     the first loop has as well, with the same start and step, is that
     counter from now on: the loops inside two fused loops can then be
     seen to go to the same rows.  */
  struct moved { tree result, init, next; };
  auto_vec<moved> phis;
  auto_vec<std::pair<tree, tree> > same_counter;
  for (gphi_iterator gsi = gsi_start_phis (h2); !gsi_end_p (gsi);)
    {
      gphi *phi = gsi.phi ();
      tree res = gimple_phi_result (phi);
      if (!virtual_operand_p (res))
	{
	  tree twin = NULL_TREE;
	  affine_iv iv2;
	  if (simple_iv (second.loop, second.loop, res, &iv2, false))
	    for (auto &p : latch_args)
	      {
		tree res1 = gimple_phi_result (p.first);
		affine_iv iv1;
		if (types_compatible_p (TREE_TYPE (res1), TREE_TYPE (res))
		    && simple_iv (first.loop, first.loop, res1, &iv1, false)
		    && operand_equal_p (iv1.base, iv2.base, 0)
		    && operand_equal_p (iv1.step, iv2.step, 0))
		  {
		    twin = res1;
		    break;
		  }
	      }
	  if (twin)
	    same_counter.safe_push (std::make_pair (res, twin));
	  else
	    phis.safe_push ({ res,
			      PHI_ARG_DEF_FROM_EDGE (phi, second.entry),
			      PHI_ARG_DEF_FROM_EDGE (phi, second.latch) });
	}
      remove_phi_node (&gsi, false);
    }
  for (auto &p : same_counter)
    {
      imm_use_iterator iter;
      gimple *use_stmt;
      use_operand_p use_p;
      FOR_EACH_IMM_USE_STMT (use_stmt, iter, p.first)
	{
	  FOR_EACH_IMM_USE_ON_STMT (use_p, iter)
	    SET_USE (use_p, p.second);
	  update_stmt (use_stmt);
	}
    }

  /* A memory phi between the loops has one argument: what uses it uses
     that.  Memory is renamed afterwards, but not names that are gone.  */
  for (basic_block bb : between)
    for (gphi_iterator gsi = gsi_start_phis (bb); !gsi_end_p (gsi);)
      {
	gphi *phi = gsi.phi ();
	tree res = gimple_phi_result (phi);
	tree arg = gimple_phi_arg_def (phi, 0);
	imm_use_iterator iter;
	gimple *use_stmt;
	use_operand_p use_p;
	FOR_EACH_IMM_USE_STMT (use_stmt, iter, res)
	  FOR_EACH_IMM_USE_ON_STMT (use_p, iter)
	    SET_USE (use_p, arg);
	remove_phi_node (&gsi, true);
      }

  /* What stood between the loops is done before them.  */
  gimple_stmt_iterator to = gsi_last_bb (before);
  for (basic_block bb : between)
    for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);)
      {
	gimple *stmt = gsi_stmt (gsi);
	if (is_gimple_debug (stmt) || gimple_code (stmt) == GIMPLE_LABEL
	    || gimple_code (stmt) == GIMPLE_PREDICT)
	  {
	    gsi_next (&gsi);
	    continue;
	  }
	gsi_move_after (&gsi, &to);
      }

  /* The first loop goes on into the second without a test.  */
  gimple_stmt_iterator gsi = gsi_last_bb (first.exiting);
  gsi_remove (&gsi, true);
  basic_block old_latch = (first.stay == first.latch ? NULL
			   : first.stay->dest);
  remove_edge (first.exit);
  first.stay->flags &= ~(EDGE_TRUE_VALUE | EDGE_FALSE_VALUE);
  first.stay->flags |= EDGE_FALLTHRU;
  first.stay->probability = profile_probability::always ();
  remove_edge (second.entry);
  redirect_edge_and_branch (first.stay, h2);
  if (old_latch)
    delete_basic_block (old_latch);
  for (basic_block bb : between)
    delete_basic_block (bb);

  /* And the second goes back to the first.  */
  edge back = redirect_edge_and_branch (second.latch, h1);
  for (auto &p : latch_args)
    add_phi_arg (p.first, p.second, back, UNKNOWN_LOCATION);
  for (auto &p : phis)
    {
      gphi *phi = create_phi_node (p.result, h1);
      add_phi_arg (phi, p.init, first.entry, UNKNOWN_LOCATION);
      add_phi_arg (phi, p.next, back, UNKNOWN_LOCATION);
    }
}

/* Notes in RANGES and PAIRS the tests at run time that fusing L1 with a
   later loop L2 takes, for the pairs of a store in one and a load or store
   in the other that may be to the same memory.  False if a pair cannot be
   tested.  */

static bool
tests_between (class loop *l1, class loop *l2, vec<fuse_range> *ranges,
	       vec<std::pair<unsigned, unsigned> > *pairs)
{
  auto_vec<gimple *> m1, m2;
  if (!memory_statements (l1, &m1) || !memory_statements (l2, &m2))
    return false;
  bool nests = l1->inner || l2->inner;
  for (gimple *a : m1)
    for (gimple *b : m2)
      if ((gimple_vdef (a) || gimple_vdef (b))
	  && !(nests ? independent_or_in_same_row (a, l1, b, l2)
	       : independent_or_in_step (a, l1, b, l2))
	  && !record_fuse_test (a, l1, b, l2, ranges, pairs))
	return false;
  return true;
}

/* The loops of CHAIN follow one another and can be fused if the arrays of
   RANGES are apart as PAIRS says.  Gives each loop a second version and
   puts a test in front of the first: if the arrays are apart, the loops
   run that are left to be fused, one straight after the other; if not,
   the copies run, as the loops ran before.  What stood in BETWEEN, the
   blocks between the loops, is moved in front.  False if that cannot be
   done; the function may have been changed all the same.  */

static bool
version_for_fusion (function *fun, const vec<fuse_loop> &chain,
		    const vec<basic_block> &between,
		    const vec<fuse_range> &ranges,
		    const vec<std::pair<unsigned, unsigned> > &pairs)
{
  basic_block before = chain[0].entry->src;

  /* What stood between the loops is done before them; it has been seen
     that it may be.  The ranges of the later loops may need it.  */
  gimple_stmt_iterator to = gsi_last_bb (before);
  for (basic_block bb : between)
    for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);)
      {
	gimple *stmt = gsi_stmt (gsi);
	if (is_gimple_debug (stmt) || gimple_code (stmt) == GIMPLE_LABEL
	    || gimple_code (stmt) == GIMPLE_PREDICT)
	  {
	    gsi_next (&gsi);
	    continue;
	  }
	gsi_move_after (&gsi, &to);
      }

  /* Two arrays are apart if one ends where the other begins, or before.  */
  tree cond = NULL_TREE;
  for (auto &p : pairs)
    {
      const fuse_range &a = ranges[p.first], &b = ranges[p.second];
      tree apart
	= fold_build2 (TRUTH_OR_EXPR, boolean_type_node,
		       fold_build2 (LE_EXPR, boolean_type_node, a.high, b.low),
		       fold_build2 (LE_EXPR, boolean_type_node, b.high, a.low));
      cond = (cond ? fold_build2 (TRUTH_AND_EXPR, boolean_type_node, cond,
				  apart) : apart);
    }
  gimple_seq stmts = NULL;
  cond = force_gimple_operand_1 (unshare_expr (cond), &stmts, is_gimple_val,
				 NULL_TREE);
  if (stmts)
    {
      gimple_stmt_iterator gsi = gsi_last_bb (before);
      gsi_insert_seq_after (&gsi, stmts, GSI_NEW_STMT);
    }

  profile_probability prob
    = profile_probability::guessed_always ().apply_scale (9, 10);
  auto_vec<basic_block> cond_bbs;
  auto_vec<class loop *> copies;
  bool ok = true;
  initialize_original_copy_tables ();
  for (const fuse_loop &fl : chain)
    {
      basic_block cond_bb;
      class loop *copy = loop_version (fl.loop, cond, &cond_bb, prob,
				       prob.invert (), prob, prob.invert (),
				       true);
      if (!copy)
	{
	  ok = false;
	  break;
	}
      cond_bbs.safe_push (cond_bb);
      copies.safe_push (copy);
    }
  free_original_copy_tables ();
  /* The copies get names of their own for what they compute.  */
  update_ssa (TODO_update_ssa_no_phi);
  /* They stay as they are.  */
  for (class loop *copy : copies)
    kept_apart.safe_push (copy->header);

  /* Each loop goes straight on into the next, past the test in front of
     that one: it is reached from the copy of the loop before it only, so
     the arrays are not apart there.  */
  for (unsigned k = 1; ok && k < chain.length (); ++k)
    {
      edge exit = single_exit (chain[k - 1].loop);
      basic_block pre = loop_preheader_edge (chain[k].loop)->src;
      edge into = find_edge (cond_bbs[k], pre);
      if (!exit || !into || !single_succ_p (pre)
	  || EDGE_COUNT (cond_bbs[k]->succs) != 2
	  || !gimple_seq_empty_p (phi_nodes (pre)))
	{
	  ok = false;
	  break;
	}
      gimple_stmt_iterator gsi = gsi_last_bb (cond_bbs[k]);
      gsi_remove (&gsi, true);
      remove_edge (into);
      edge other = single_succ_edge (cond_bbs[k]);
      other->flags &= ~(EDGE_TRUE_VALUE | EDGE_FALSE_VALUE);
      other->flags |= EDGE_FALLTHRU;
      other->probability = profile_probability::always ();
      redirect_edge_and_branch (exit, pre);
    }
  if (ok)
    {
      /* What the test found holds in each of the loops, whichever two are
	 fused first.  */
      for (const fuse_loop &fl : chain)
	for (auto &p : pairs)
	  known_apart.safe_push ({ fl.header, ranges[p.first].base,
				   ranges[p.second].base });
      if (dump_file)
	fprintf (dump_file, "loop-fuse: %u loops from loop %d on are "
		 "versioned: %u pairs of arrays are tested for overlap at "
		 "run time\n", chain.length (), chain[0].loop->num,
		 pairs.length ());
    }
  free_dominance_info (CDI_DOMINATORS);
  free_dominance_info (CDI_POST_DOMINATORS);
  mark_virtual_operands_for_renaming (fun);
  update_ssa (TODO_update_ssa_only_virtuals);
  return ok;
}

/* Fuses the loops of FUN that can be fused; if ONLY_GROUPS, only those
   that "#pragma loopopt fuse_group" gave the same group.  Loops that were
   given different groups, and a loop with a group and one without, stay
   apart in any case.  */

unsigned
fuse_loops (function *fun, bool only_groups)
{
  unsigned fused = 0;
  bool again = true;
  while (again)
    {
      again = false;
      for (auto loop : loops_list (fun, 0))
	{
	  fuse_loop first, second;
	  auto_vec<basic_block> between;
	  if (only_groups && !fuse_group (loop))
	    continue;
	  if (kept_apart_p (loop) || !analyze (loop, &first))
	    continue;
	  class loop *next = next_loop (first, &between);
	  if (!next || next == loop || kept_apart_p (next))
	    continue;
	  if (fuse_group (loop) != fuse_group (next))
	    {
	      no (loop, "not in one fusion group with the next loop");
	      continue;
	    }
	  auto_vec<fuse_range> ranges;
	  auto_vec<std::pair<unsigned, unsigned> > pairs;
	  if (!analyze (next, &second)
	      || !can_fuse (first, second, between, &ranges, &pairs))
	    continue;
	  if (!pairs.is_empty ())
	    {
	      /* Arrays have to be apart that are not known to be.  The
		 loops get a second version each for that, and so do the
		 loops of the same group that follow and can be fused with
		 them: one test in front of them all.  They are fused when
		 the function is looked at again.  */
	      /* Begin with the first loop of the group that can be fused
		 with its next: if that is one in front of this loop, this
		 loop is taken when that one is looked at.  */
	      bool has_earlier = false;
	      for (auto prev : loops_list (fun, 0))
		{
		  fuse_loop earlier;
		  auto_vec<basic_block> gap;
		  auto_vec<fuse_range> r;
		  auto_vec<std::pair<unsigned, unsigned> > p;
		  if (prev != loop && !kept_apart_p (prev)
		      && fuse_group (prev) == fuse_group (loop)
		      && analyze (prev, &earlier)
		      && next_loop (earlier, &gap) == loop
		      && can_fuse (earlier, first, gap, &r, &p))
		    {
		      has_earlier = true;
		      break;
		    }
		}
	      if (has_earlier)
		continue;

	      auto_vec<fuse_loop> chain;
	      auto_vec<basic_block> moved;
	      chain.safe_push (first);
	      chain.safe_push (second);
	      moved.safe_splice (between);
	      while (true)
		{
		  fuse_loop more;
		  auto_vec<basic_block> gap;
		  class loop *after = next_loop (chain.last (), &gap);
		  /* A loop that is not taken leaves no tests behind: they
		     would be of what is computed after the loops that are
		     taken.  */
		  auto_vec<fuse_range> ranges_before;
		  auto_vec<std::pair<unsigned, unsigned> > pairs_before;
		  ranges_before.safe_splice (ranges);
		  pairs_before.safe_splice (pairs);
		  bool fits = (after && !kept_apart_p (after)
			       && fuse_group (after) == fuse_group (loop)
			       && analyze (after, &more)
			       && can_fuse (chain.last (), more, gap, &ranges,
					    &pairs));
		  /* And with the loops further in front.  */
		  for (unsigned k = 0; fits && k + 1 < chain.length (); ++k)
		    {
		      auto_vec<gimple *> mems;
		      fits = (!has_live_out (chain[k].loop)
			      && memory_statements (chain[k].loop, &mems)
			      && can_hoist (gap, chain[k].loop, mems)
			      && tests_between (chain[k].loop, after, &ranges,
						&pairs));
		    }
		  if (!fits)
		    {
		      ranges.truncate (0);
		      ranges.safe_splice (ranges_before);
		      pairs.truncate (0);
		      pairs.safe_splice (pairs_before);
		      break;
		    }
		  chain.safe_push (more);
		  moved.safe_splice (gap);
		}
	      bool versioned = version_for_fusion (fun, chain, moved, ranges,
						   pairs);
	      loops_state_set (LOOPS_NEED_FIXUP);
	      cleanup_tree_cfg ();
	      scev_reset ();
	      again = versioned;
	      break;
	    }
	  if (dump_file)
	    fprintf (dump_file, "loop-fuse: loops %d and %d fused\n",
		     loop->num, next->num);
	  /* The loop that results is found anew below, and what the
	     pragma said about the first loop would be lost with it.  */
	  basic_block header = first.header;
	  unsigned loopopt = loop->loopopt;
	  fuse (first, second, between);
	  fused++;

	  /* Everything that was known about the loops is out of date.  */
	  free_dominance_info (CDI_DOMINATORS);
	  free_dominance_info (CDI_POST_DOMINATORS);
	  loops_state_set (LOOPS_NEED_FIXUP);
	  mark_virtual_operands_for_renaming (fun);
	  update_ssa (TODO_update_ssa_only_virtuals);
	  cleanup_tree_cfg ();
	  scev_reset ();
	  if (header->loop_father->header == header)
	    header->loop_father->loopopt |= loopopt;
	  again = true;
	  break;
	}
    }
  return fused;
}

const pass_data pass_data_loop_fuse =
{
  GIMPLE_PASS, /* type */
  "lfuse", /* name */
  OPTGROUP_LOOP, /* optinfo_flags */
  TV_TREE_LOOP_FUSE, /* tv_id */
  PROP_cfg | PROP_ssa, /* properties_required */
  0, /* properties_provided */
  0, /* properties_destroyed */
  0, /* todo_flags_start */
  0, /* todo_flags_finish */
};

class pass_loop_fuse : public gimple_opt_pass
{
public:
  pass_loop_fuse (gcc::context *ctxt)
    : gimple_opt_pass (pass_data_loop_fuse, ctxt)
  {}

  bool gate (function *) final override
  {
    return optimize;
  }

  unsigned int execute (function *fun) final override
  {
    /* "#pragma loopopt nofuse" keeps the loops of a function apart, and
       where some function of the program has "fuse", only those that have
       it are taken.  */
    if (lookup_attribute ("loopopt nofuse", DECL_ATTRIBUTES (fun->decl)))
      return 0;
    bool all = flag_lto_loop_fusion;
    if (all)
      {
	static int selected = -1;
	if (selected < 0)
	  {
	    selected = 0;
	    cgraph_node *node;
	    FOR_EACH_FUNCTION (node)
	      if (lookup_attribute ("loopopt fuse",
				    DECL_ATTRIBUTES (node->decl)))
		selected = 1;
	  }
	if (selected
	    && !lookup_attribute ("loopopt fuse", DECL_ATTRIBUTES (fun->decl)))
	  all = false;
      }
    /* Without the option, and for a function that the option leaves out,
       only the loops that "#pragma loopopt fuse_group" names.  */
    if (!all)
      {
	bool groups = false;
	for (auto loop : loops_list (fun, 0))
	  groups |= LOOPOPT_FUSE_GROUP (loop->loopopt) != 0;
	if (!groups)
	  return 0;
      }

    loop_optimizer_init (LOOPS_NORMAL | LOOPS_HAVE_RECORDED_EXITS);
    known_apart.truncate (0);
    kept_apart.truncate (0);
    unsigned fused = 0;
    if (number_of_loops (fun) > 2)
      {
	scev_initialize ();
	fused = fuse_loops (fun, !all);
	scev_finalize ();
      }
    loop_optimizer_finalize ();
    return fused ? TODO_cleanup_cfg | TODO_update_ssa_only_virtuals : 0;
  }
}; // class pass_loop_fuse

} // anon namespace

gimple_opt_pass *
make_pass_loop_fuse (gcc::context *ctxt)
{
  return new pass_loop_fuse (ctxt);
}

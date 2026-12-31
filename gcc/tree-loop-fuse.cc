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
  if (loop->inner)
    return no (loop, "not innermost");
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
  free_data_ref (da);
  free_data_ref (db);
  return ok;
}

/* May FIRST and SECOND be fused, with BETWEEN between them?  */

static bool
can_fuse (const fuse_loop &first, const fuse_loop &second,
	  const vec<basic_block> &between)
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

  for (gimple *a : m1)
    for (gimple *b : m2)
      if ((gimple_vdef (a) || gimple_vdef (b))
	  && !independent_or_in_step (a, l1, b, l2))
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

  /* The phis of the second header move to the first.  */
  struct moved { tree result, init, next; };
  auto_vec<moved> phis;
  for (gphi_iterator gsi = gsi_start_phis (h2); !gsi_end_p (gsi);)
    {
      gphi *phi = gsi.phi ();
      if (!virtual_operand_p (gimple_phi_result (phi)))
	phis.safe_push ({ gimple_phi_result (phi),
			  PHI_ARG_DEF_FROM_EDGE (phi, second.entry),
			  PHI_ARG_DEF_FROM_EDGE (phi, second.latch) });
      remove_phi_node (&gsi, false);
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

unsigned
fuse_loops (function *fun)
{
  unsigned fused = 0;
  bool again = true;
  while (again)
    {
      again = false;
      for (auto loop : loops_list (fun, LI_ONLY_INNERMOST))
	{
	  fuse_loop first, second;
	  auto_vec<basic_block> between;
	  if (!analyze (loop, &first))
	    continue;
	  class loop *next = next_loop (first, &between);
	  if (!next || next == loop || !analyze (next, &second)
	      || !can_fuse (first, second, between))
	    continue;
	  if (dump_file)
	    fprintf (dump_file, "loop-fuse: loops %d and %d fused\n",
		     loop->num, next->num);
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
    return optimize && flag_lto_loop_fusion;
  }

  unsigned int execute (function *fun) final override
  {
    /* "#pragma loopopt nofuse" keeps the loops of a function apart, and
       where some function of the program has "fuse", only those that have
       it are taken.  */
    if (lookup_attribute ("loopopt nofuse", DECL_ATTRIBUTES (fun->decl)))
      return 0;
    static int selected = -1;
    if (selected < 0)
      {
	selected = 0;
	cgraph_node *node;
	FOR_EACH_FUNCTION (node)
	  if (lookup_attribute ("loopopt fuse", DECL_ATTRIBUTES (node->decl)))
	    selected = 1;
      }
    if (selected
	&& !lookup_attribute ("loopopt fuse", DECL_ATTRIBUTES (fun->decl)))
      return 0;

    loop_optimizer_init (LOOPS_NORMAL | LOOPS_HAVE_RECORDED_EXITS);
    unsigned fused = 0;
    if (number_of_loops (fun) > 2)
      {
	scev_initialize ();
	fused = fuse_loops (fun);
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

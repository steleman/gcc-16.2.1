/* Loop unfolding: peeling the first iterations of a loop after which
   variables are invariant or linear in the loop counter.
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

/* After L. Song, K. Kavi and R. Cytron, "An Unfolding-Based Loop
   Optimization Technique", SCOPES 2003.

   A variable that a loop carries from one iteration to the next is often
   irregular only at the start:

     for (i = 0; i < n; i++)
       {
	 a[i] = b[i] + b[j];
	 j = i - wrap;
	 wrap = 1;
       }

   wrap is 1 from the second iteration on, and j is i - 2 from the third.
   With two iterations done ahead of the loop, the loop itself has nothing
   but its counter, and can be vectorized.

   For every value that goes around the loop (a PHI node in the header) the
   pass computes after how many iterations it is determined: invariant, or
   a linear function of the counter.

     - A value from outside the loop, and an induction variable, are
       determined from the start: 0.
     - A header PHI is determined one iteration after the value that it
       gets from the latch.
     - A value computed from others, without reading memory, is determined
       when they all are.  If one of them is linear and not invariant, the
       operation has to keep it linear: an addition, a subtraction, a
       conversion, a multiplication by something invariant.
     - A value that is one of several, chosen by a test (a PHI at the join
       of a conditional), is determined when the values are and the test
       is invariant.
       If one of the values is the header PHI that is being asked about,
       the conditional either keeps the variable as it is or gives it a
       determined value, and the same every time once the test is
       determined; so that value does not count.

   The loop is peeled as many times as the largest of these numbers, within
   the limits of --param loop-unfold-max-iterations and
   --param loop-unfold-max-insns.  What the peeled iterations make constant
   is found by PRE, which follows, and what they make linear is recognized
   by scalar evolution in the loop passes.  */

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
#include "cfgloopmanip.h"
#include "fold-const.h"
#include "gimple-iterator.h"
#include "gimple-pretty-print.h"
#include "tree-cfg.h"
#include "tree-into-ssa.h"
#include "tree-ssa.h"
#include "tree-ssa-loop.h"
#include "tree-ssa-loop-manip.h"
#include "tree-ssa-loop-niter.h"
#include "tree-scalar-evolution.h"
#include "tree-inline.h"
#include "predict.h"
#include "dbgcnt.h"
#include "tree-vectorizer.h"

namespace {

/* The analysis of one loop.  */

class unfolding
{
public:
  unfolding (class loop *loop) : m_loop (loop) {}
  int iterations ();

private:
  int determined_after (tree, tree, int, bool *);
  int join_determined_after (gphi *, tree, int, bool *);

  class loop *m_loop;
  /* Values that are being asked about, to stop at cycles, and values that
     are known.  A number is kept only if it was found without the rule for
     the header PHI itself, which holds for that PHI alone.  */
  hash_set<tree> m_visiting;
  hash_map<tree, std::pair<int, bool> > m_known;
};

/* Whether an operation with code CODE on a linear function of the loop
   counter, and otherwise on invariant values, gives one.  */

bool
keeps_linear_p (enum tree_code code)
{
  switch (code)
    {
    case SSA_NAME:
    case PLUS_EXPR:
    case MINUS_EXPR:
    case POINTER_PLUS_EXPR:
    case NEGATE_EXPR:
    case MULT_EXPR:
    CASE_CONVERT:
      return true;
    default:
      return false;
    }
}

/* After how many iterations the value V, used in the loop, is determined;
   -1 if it is not known to be.  *LINEAR is set if it is then a linear
   function of the loop counter and not invariant.  SELF is the result of
   the header PHI whose latch value is being followed through joins only,
   or NULL.  */

int
unfolding::determined_after (tree v, tree self, int depth, bool *linear)
{
  *linear = false;
  if (TREE_CODE (v) != SSA_NAME)
    return is_gimple_min_invariant (v) ? 0 : -1;

  gimple *def = SSA_NAME_DEF_STMT (v);
  basic_block bb = gimple_bb (def);
  if (!bb || !flow_bb_inside_loop_p (m_loop, bb))
    return 0;

  if (depth > 64 || SSA_NAME_OCCURS_IN_ABNORMAL_PHI (v))
    return -1;
  if (std::pair<int, bool> *known = m_known.get (v))
    {
      *linear = known->second;
      return known->first;
    }
  if (m_visiting.contains (v))
    return -1;

  /* An induction variable, or what scalar evolution already sees as
     invariant.  */
  affine_iv iv;
  if (simple_iv (m_loop, m_loop, v, &iv, false))
    {
      *linear = !integer_zerop (iv.step);
      m_known.put (v, std::make_pair (0, *linear));
      return 0;
    }

  m_visiting.add (v);
  int n = -1;
  bool general = true;
  if (gphi *phi = dyn_cast<gphi *> (def))
    {
      if (bb == m_loop->header)
	{
	  /* One iteration after what comes around.  */
	  tree latch = PHI_ARG_DEF_FROM_EDGE (phi, loop_latch_edge (m_loop));
	  int k = determined_after (latch, v, depth + 1, linear);
	  n = k < 0 ? -1 : k + 1;
	}
      else
	{
	  n = join_determined_after (phi, self, depth, linear);
	  general = self == NULL_TREE;
	}
    }
  else if (is_gimple_assign (def)
	   && !gimple_vuse (def)
	   && !gimple_has_volatile_ops (def)
	   && !gimple_has_side_effects (def))
    {
      n = 0;
      unsigned linear_ops = 0;
      ssa_op_iter iter;
      tree op;
      FOR_EACH_SSA_TREE_OPERAND (op, def, iter, SSA_OP_USE)
	{
	  bool op_linear;
	  int k = determined_after (op, NULL_TREE, depth + 1, &op_linear);
	  if (k < 0)
	    {
	      n = -1;
	      break;
	    }
	  n = MAX (n, k);
	  linear_ops += op_linear;
	}
      if (n >= 0 && linear_ops)
	{
	  enum tree_code code = gimple_assign_rhs_code (def);
	  /* The product of two linear functions is not one.  */
	  if (!keeps_linear_p (code)
	      || (code == MULT_EXPR && linear_ops > 1))
	    n = -1;
	  else
	    *linear = true;
	}
    }
  m_visiting.remove (v);
  if (n < 0)
    *linear = false;
  else if (general)
    m_known.put (v, std::make_pair (n, *linear));
  return n;
}

/* The same for the result of PHI, at the join of a conditional inside the
   loop.  */

int
unfolding::join_determined_after (gphi *phi, tree self, int depth,
				  bool *linear)
{
  *linear = false;
  basic_block bb = gimple_bb (phi);
  if (bb->loop_father != m_loop)
    return -1;

  /* The conditional has to be plain: one test, and each way into the join
     is the block of the test or a block that only that test leads to.  */
  basic_block test = get_immediate_dominator (CDI_DOMINATORS, bb);
  if (!test || !flow_bb_inside_loop_p (m_loop, test))
    return -1;
  gcond *cond = safe_dyn_cast<gcond *> (*gsi_last_bb (test));
  if (!cond)
    return -1;
  edge e;
  edge_iterator ei;
  FOR_EACH_EDGE (e, ei, bb->preds)
    if (e->src != test
	&& !(single_pred_p (e->src) && single_pred (e->src) == test))
      return -1;

  /* The test has to become invariant: one that follows the counter keeps
     changing its answer.  */
  bool side_linear;
  int n = determined_after (gimple_cond_lhs (cond), NULL_TREE, depth + 1,
			    &side_linear);
  if (n < 0 || side_linear)
    return -1;
  int k = determined_after (gimple_cond_rhs (cond), NULL_TREE, depth + 1,
			    &side_linear);
  if (k < 0 || side_linear)
    return -1;
  n = MAX (n, k);

  for (unsigned i = 0; i < gimple_phi_num_args (phi); i++)
    {
      tree arg = gimple_phi_arg_def (phi, i);
      /* The variable as it was: see the head of the file.  */
      if (self && arg == self)
	continue;
      bool arg_linear;
      k = determined_after (arg, self, depth + 1, &arg_linear);
      if (k < 0)
	return -1;
      n = MAX (n, k);
      *linear |= arg_linear;
    }
  return n;
}

/* The number of iterations to peel from the loop: the most that a value
   carried around it needs, 0 if none needs any.  */

int
unfolding::iterations ()
{
  int most = 0;
  for (gphi_iterator gsi = gsi_start_phis (m_loop->header); !gsi_end_p (gsi);
       gsi_next (&gsi))
    {
      gphi *phi = gsi.phi ();
      tree res = gimple_phi_result (phi);
      if (virtual_operand_p (res) || has_zero_uses (res))
	continue;
      bool linear;
      int n = determined_after (res, NULL_TREE, 0, &linear);
      if (dump_file && (dump_flags & TDF_DETAILS))
	{
	  fprintf (dump_file, "  ");
	  print_generic_expr (dump_file, res, TDF_SLIM);
	  if (n < 0)
	    fprintf (dump_file, ": not determined\n");
	  else
	    fprintf (dump_file, ": determined after %d iteration%s (%s)\n", n,
		     n == 1 ? "" : "s", linear ? "linear" : "invariant");
	}
      if (n > param_loop_unfold_max_iterations)
	continue;
      most = MAX (most, n);
    }
  return most;
}

/* Peels N iterations from LOOP.  Returns whether it did.  */

bool
peel (class loop *loop, int n)
{
  if (!can_duplicate_loop_p (loop))
    return false;
  if (!dbg_cnt (gimple_unroll))
    return false;

  initialize_original_copy_tables ();
  auto_sbitmap wont_exit (n + 1);
  bitmap_clear (wont_exit);
  auto_vec<edge> to_remove;
  bool done = gimple_duplicate_loop_body_to_header_edge
    (loop, loop_preheader_edge (loop), n, wont_exit, NULL, &to_remove,
     DLTHE_FLAG_UPDATE_FREQ | DLTHE_RECORD_HIERARCHICAL_DISCRIMINATOR);
  free_original_copy_tables ();
  if (!done)
    return false;
  gcc_assert (to_remove.is_empty ());
  adjust_loop_info_after_peeling (loop, n, true);
  return true;
}

unsigned int
unfold_loops (function *fun)
{
  bool changed = false;
  for (auto loop : loops_list (fun, LI_ONLY_INNERMOST))
    {
      /* "#pragma loopopt unfold" and "nounfold" come before the option.  */
      if ((loop->loopopt & LOOPOPT_NOUNFOLD)
	  || !(flag_loop_unfolding || (loop->loopopt & LOOPOPT_UNFOLD)))
	continue;

      if (loop->unroll
	  || !optimize_loop_for_speed_p (loop)
	  || !single_exit (loop)
	  || !loop_preheader_edge (loop)
	  || !loop_latch_edge (loop))
	continue;

      if (dump_file && (dump_flags & TDF_DETAILS))
	fprintf (dump_file, "Loop %d:\n", loop->num);
      int n = unfolding (loop).iterations ();
      if (n == 0)
	continue;

      /* A loop that is known to run no longer than that is left to
	 complete unrolling.  */
      HOST_WIDE_INT most = max_loop_iterations_int (loop);
      if (most >= 0 && most <= n)
	{
	  if (dump_file && (dump_flags & TDF_DETAILS))
	    fprintf (dump_file, "  not unfolded: it runs %d times at most\n",
		     (int) most);
	  continue;
	}
      unsigned size = tree_num_loop_insns (loop, &eni_size_weights);
      if (size * n > (unsigned) param_loop_unfold_max_insns)
	{
	  if (dump_file && (dump_flags & TDF_DETAILS))
	    fprintf (dump_file, "  not unfolded: %d iterations of %u insns "
		     "are more than --param loop-unfold-max-insns\n", n, size);
	  continue;
	}
      dump_user_location_t where = find_loop_location (loop);
      if (!peel (loop, n))
	{
	  if (dump_file && (dump_flags & TDF_DETAILS))
	    fprintf (dump_file, "  not unfolded: the loop cannot be copied\n");
	  continue;
	}
      changed = true;
      if (dump_enabled_p ())
	dump_printf_loc (MSG_OPTIMIZED_LOCATIONS | TDF_DETAILS,
			 where,
			 "loop unfolded: %d iteration%s peeled\n", n,
			 n == 1 ? "" : "s");
    }

  if (!changed)
    return 0;
  free_numbers_of_iterations_estimates (fun);
  scev_reset ();
  /* The copies define the names of the loop again.  */
  if (loops_state_satisfies_p (LOOP_CLOSED_SSA))
    rewrite_into_loop_closed_ssa (NULL, TODO_update_ssa);
  else
    update_ssa (TODO_update_ssa);
  return TODO_cleanup_cfg;
}

const pass_data pass_data_loop_unfold =
{
  GIMPLE_PASS, /* type */
  "unfold", /* name */
  OPTGROUP_LOOP, /* optinfo_flags */
  TV_TREE_LOOP_UNFOLD, /* tv_id */
  ( PROP_cfg | PROP_ssa ), /* properties_required */
  0, /* properties_provided */
  0, /* properties_destroyed */
  0, /* todo_flags_start */
  0, /* todo_flags_finish */
};

class pass_loop_unfold : public gimple_opt_pass
{
public:
  pass_loop_unfold (gcc::context *ctxt)
    : gimple_opt_pass (pass_data_loop_unfold, ctxt)
  {}

  bool gate (function *fun) final override
  {
    if (flag_loop_unfolding)
      return true;
    /* Without the option, for the loops that "#pragma loopopt unfold" was
       given for.  */
    if (optimize && loops_for_fn (fun))
      for (auto loop : loops_list (fun, 0))
	if (loop->loopopt & LOOPOPT_UNFOLD)
	  return true;
    return false;
  }

  unsigned int execute (function *fun) final override
  {
    /* Before PRE, which makes one value of what the peeled iterations and
       the loop both compute, and so finds what has become invariant; the
       loop passes then see a loop with its counter only.  */
    loop_optimizer_init (LOOPS_NORMAL | LOOPS_HAVE_RECORDED_EXITS);
    unsigned todo = 0;
    if (number_of_loops (fun) > 1)
      {
	scev_initialize ();
	todo = unfold_loops (fun);
	scev_finalize ();
      }
    loop_optimizer_finalize ();
    return todo;
  }
};

} // anon namespace

gimple_opt_pass *
make_pass_loop_unfold (gcc::context *ctxt)
{
  return new pass_loop_unfold (ctxt);
}

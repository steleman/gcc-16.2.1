/* A version of a function for global flags that are unset.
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

/* A program often tests global flags that are almost never set: is
   tracing on, is error correction on, is a fault being simulated.  A
   function that calls several small routines, each of which tests such
   flags around its loop, has after inlining a row of loops with tests and
   rarely made calls between them, and those keep the loops apart.

   This pass, part of -flto-loop-fusion, makes a second version of such a
   function for the case in which the flags have the values they were
   initialized with, and enters it when they do.  In the version the tests
   are folded and what they guard is gone.

   A flag is a static variable of an integer type whose address is not
   taken: it is only loaded and stored whole, by name, so every store to
   it is known.  The version is right as long as the flags keep their
   values while it runs, and is kept only if nothing that is left in it
   can store one of them, itself or through what it calls.  A call to code
   outside can only store a flag by calling back in, through a function
   that is visible outside or whose address is taken.

   It is a late IPA pass: with -flto it sees one partition, and treats a
   variable or function that another partition shares as visible
   outside.  */

#define INCLUDE_MAP
#define INCLUDE_SET
#define INCLUDE_FUNCTIONAL
#include "config.h"
#include "system.h"
#include "coretypes.h"
#include "backend.h"
#include "tree.h"
#include "gimple.h"
#include "tree-pass.h"
#include "ssa.h"
#include "cgraph.h"
#include "fold-const.h"
#include "gimple-iterator.h"
#include "gimple-fold.h"
#include "gimple-walk.h"
#include "gimple-pretty-print.h"
#include "tree-cfg.h"
#include "tree-cfgcleanup.h"
#include "tree-dfa.h"
#include "tree-into-ssa.h"
#include "tree-ssa.h"
#include "cfgloop.h"
#include "cfganal.h"
#include "cfghooks.h"
#include "builtins.h"
#include "diagnostic-core.h"
#include "tree-inline.h"

namespace {

typedef std::set<tree> flag_set;

/* What a function may do to the flags.  */

struct effects
{
  flag_set stores;
  /* It makes a call that may come back into the program anywhere that the
     outside can.  */
  bool outside = false;
};

class flag_versioning
{
public:
  unsigned run ();

private:
  void find_flags ();
  void find_effects ();
  bool call_stores (cgraph_node *node, gcall *call, flag_set *stores);
  flag_set stores_of (cgraph_node *node);
  cgraph_node *make_version (cgraph_node *node, const flag_set &assumed,
			     flag_set *bad);
  bool version (cgraph_node *node);
  void enter (cgraph_node *node, cgraph_node *fast, const flag_set &assumed);

  flag_set flags;
  std::map<cgraph_node *, effects> effects_of;
  flag_set outside_stores;
  std::map<cgraph_node *, std::pair<cgraph_node *, flag_set> > versions;
  unsigned made = 0;
};

static bool
has_body_here (cgraph_node *node)
{
  return (node->has_gimple_body_p () && !node->in_other_partition
	  && !node->inlined_to && !node->alias && !node->thunk);
}

/* A static variable that could be a flag.  */

static bool
candidate_p (tree t)
{
  if (!VAR_P (t) || !is_global_var (t) || !INTEGRAL_TYPE_P (TREE_TYPE (t))
      || TREE_THIS_VOLATILE (t) || DECL_EXTERNAL (t) || TREE_READONLY (t)
      || DECL_THREAD_LOCAL_P (t))
    return false;
  varpool_node *v = varpool_node::get (t);
  return (v && !v->externally_visible && !v->used_from_other_partition
	  && !v->in_other_partition && !v->force_output && !v->alias
	  && v->definition);
}

/* What a flag was initialized with.  */

static tree
initial_value (tree flag)
{
  tree init = DECL_INITIAL (flag);
  if (init && TREE_CODE (init) == INTEGER_CST)
    return fold_convert (TREE_TYPE (flag), init);
  return build_zero_cst (TREE_TYPE (flag));
}

struct mention_info
{
  std::map<tree, unsigned> *counts;
};

static tree
count_mentions (tree *tp, int *, void *data)
{
  walk_stmt_info *wi = (walk_stmt_info *) data;
  mention_info *mi = (mention_info *) wi->info;
  if (VAR_P (*tp) && is_global_var (*tp))
    (*mi->counts)[*tp]++;
  return NULL_TREE;
}

/* The flag that STMT loads whole, if it does.  */

static tree
loaded_flag (gimple *stmt)
{
  if (gimple_assign_single_p (stmt)
      && VAR_P (gimple_assign_rhs1 (stmt))
      && TREE_CODE (gimple_assign_lhs (stmt)) == SSA_NAME)
    return gimple_assign_rhs1 (stmt);
  return NULL_TREE;
}

/* The flag that STMT stores whole, if it does.  */

static tree
stored_flag (gimple *stmt)
{
  if (gimple_assign_single_p (stmt) && VAR_P (gimple_assign_lhs (stmt))
      && is_gimple_val (gimple_assign_rhs1 (stmt)))
    return gimple_assign_lhs (stmt);
  return NULL_TREE;
}

void
flag_versioning::find_flags ()
{
  flag_set not_flags;
  cgraph_node *node;
  FOR_EACH_DEFINED_FUNCTION (node)
    {
      if (!has_body_here (node))
	continue;
      basic_block bb;
      FOR_EACH_BB_FN (bb, DECL_STRUCT_FUNCTION (node->decl))
	for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);
	     gsi_next (&gsi))
	  {
	    gimple *stmt = gsi_stmt (gsi);
	    if (is_gimple_debug (stmt))
	      continue;
	    std::map<tree, unsigned> counts;
	    mention_info mi = { &counts };
	    walk_stmt_info wi;
	    memset (&wi, 0, sizeof (wi));
	    wi.info = &mi;
	    walk_gimple_op (stmt, count_mentions, &wi);
	    tree simple = loaded_flag (stmt);
	    if (!simple)
	      simple = stored_flag (stmt);
	    for (auto &c : counts)
	      if (c.first == simple && c.second == 1 && candidate_p (simple))
		flags.insert (simple);
	      else
		not_flags.insert (c.first);
	  }
    }
  for (tree t : not_flags)
    flags.erase (t);
}

/* Is the address of NODE given to something that may call it while the
   program runs on?  A function that is only registered to be called when
   the program exits is not.  */

static bool
address_goes_outside (cgraph_node *node)
{
  if (!node->address_taken)
    return false;
  ipa_ref *ref;
  for (unsigned i = 0; node->iterate_referring (i, ref); i++)
    {
      if (ref->use != IPA_REF_ADDR)
	continue;
      gcall *call = ref->stmt ? dyn_cast <gcall *> (ref->stmt) : NULL;
      tree callee = call ? gimple_call_fndecl (call) : NULL_TREE;
      if (!callee || !DECL_NAME (callee)
	  || (strcmp (IDENTIFIER_POINTER (DECL_NAME (callee)), "atexit") != 0
	      && strcmp (IDENTIFIER_POINTER (DECL_NAME (callee)),
			 "at_quick_exit") != 0))
	return true;
    }
  return false;
}

/* A call to something outside the program that cannot come back into it.  */

static bool
cannot_reenter (gcall *call)
{
  if (gimple_call_noreturn_p (call))
    return true;
  if (gimple_call_internal_p (call))
    return true;
  tree fndecl = gimple_call_fndecl (call);
  if (!fndecl)
    return false;
  /* A function that is given a function may call it.  */
  for (unsigned i = 0; i < gimple_call_num_args (call); ++i)
    {
      tree arg = gimple_call_arg (call, i);
      if (TREE_CODE (arg) == ADDR_EXPR
	  && TREE_CODE (TREE_OPERAND (arg, 0)) == FUNCTION_DECL)
	return false;
    }
  return fndecl_built_in_p (fndecl, BUILT_IN_NORMAL);
}

/* The function that CALL calls, if its body is here.  */

static cgraph_node *
called_here (gcall *call)
{
  tree fndecl = gimple_call_fndecl (call);
  cgraph_node *callee = fndecl ? cgraph_node::get (fndecl) : NULL;
  if (callee)
    callee = callee->ultimate_alias_target ();
  return callee && has_body_here (callee) ? callee : NULL;
}

void
flag_versioning::find_effects ()
{
  std::map<cgraph_node *, std::set<cgraph_node *> > callees;
  cgraph_node *node;
  FOR_EACH_DEFINED_FUNCTION (node)
    {
      if (!has_body_here (node))
	continue;
      effects &e = effects_of[node];
      basic_block bb;
      FOR_EACH_BB_FN (bb, DECL_STRUCT_FUNCTION (node->decl))
	for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);
	     gsi_next (&gsi))
	  {
	    gimple *stmt = gsi_stmt (gsi);
	    if (tree flag = stored_flag (stmt))
	      {
		if (flags.count (flag))
		  e.stores.insert (flag);
	      }
	    else if (gcall *call = dyn_cast <gcall *> (stmt))
	      {
		if (cgraph_node *callee = called_here (call))
		  callees[node].insert (callee);
		else if (!cannot_reenter (call))
		  e.outside = true;
	      }
	  }
    }

  bool changed = true;
  while (changed)
    {
      changed = false;
      for (auto &c : callees)
	{
	  effects &e = effects_of[c.first];
	  for (cgraph_node *callee : c.second)
	    {
	      effects &ce = effects_of[callee];
	      if (ce.outside && !e.outside)
		e.outside = changed = true;
	      for (tree flag : ce.stores)
		changed |= e.stores.insert (flag).second;
	    }
	}
      FOR_EACH_DEFINED_FUNCTION (node)
	{
	  if (!has_body_here (node))
	    continue;
	  bool visible = (node->externally_visible
			  || node->used_from_other_partition);
	  /* What is outside a hosted program does not call its main.  */
	  if (visible && MAIN_NAME_P (DECL_NAME (node->decl)))
	    visible = false;
	  if (!visible && !address_goes_outside (node))
	    continue;
	  for (tree flag : effects_of[node].stores)
	    changed |= outside_stores.insert (flag).second;
	}
      for (auto &e : effects_of)
	if (e.second.outside)
	  for (tree flag : outside_stores)
	    changed |= e.second.stores.insert (flag).second;
    }
}

/* Adds to STORES the flags that CALL, in NODE, may store.  */

bool
flag_versioning::call_stores (cgraph_node *, gcall *call, flag_set *stores)
{
  if (cgraph_node *callee = called_here (call))
    {
      auto it = effects_of.find (callee);
      if (it == effects_of.end ())
	return false;
      stores->insert (it->second.stores.begin (), it->second.stores.end ());
      return true;
    }
  if (!cannot_reenter (call))
    stores->insert (outside_stores.begin (), outside_stores.end ());
  return true;
}

flag_set
flag_versioning::stores_of (cgraph_node *node)
{
  flag_set stores;
  basic_block bb;
  FOR_EACH_BB_FN (bb, DECL_STRUCT_FUNCTION (node->decl))
    for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);
	 gsi_next (&gsi))
      {
	gimple *stmt = gsi_stmt (gsi);
	if (tree flag = stored_flag (stmt))
	  {
	    if (flags.count (flag))
	      stores.insert (flag);
	  }
	else if (gcall *call = dyn_cast <gcall *> (stmt))
	  call_stores (node, call, &stores);
      }
  return stores;
}

/* The number of calls in NODE that are not to built-in functions.  */

static unsigned
count_calls (cgraph_node *node)
{
  unsigned n = 0;
  basic_block bb;
  FOR_EACH_BB_FN (bb, DECL_STRUCT_FUNCTION (node->decl))
    for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);
	 gsi_next (&gsi))
      if (gcall *call = dyn_cast <gcall *> (gsi_stmt (gsi)))
	n += !gimple_call_internal_p (call);
  return n;
}

/* Folds what has become constant in the current function, and removes the
   blocks that are no longer reached.  */

static void
fold_function ()
{
  bool changed = true;
  while (changed)
    {
      changed = false;
      basic_block bb;
      auto_vec<std::pair<tree, tree> > constants;
      FOR_EACH_BB_FN (bb, cfun)
	{
	  for (gphi_iterator gsi = gsi_start_phis (bb); !gsi_end_p (gsi);
	       gsi_next (&gsi))
	    {
	      gphi *phi = gsi.phi ();
	      tree res = gimple_phi_result (phi);
	      if (virtual_operand_p (res) || has_zero_uses (res))
		continue;
	      tree same = NULL_TREE;
	      bool all = gimple_phi_num_args (phi) > 0;
	      for (unsigned i = 0; all && i < gimple_phi_num_args (phi); ++i)
		{
		  tree arg = gimple_phi_arg_def (phi, i);
		  if (!is_gimple_min_invariant (arg)
		      || (same && !operand_equal_p (same, arg)))
		    all = false;
		  same = arg;
		}
	      if (all && same)
		constants.safe_push (std::make_pair (res, same));
	    }
	  for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);
	       gsi_next (&gsi))
	    {
	      gimple *stmt = gsi_stmt (gsi);
	      if (!is_gimple_assign (stmt)
		  || TREE_CODE (gimple_assign_lhs (stmt)) != SSA_NAME
		  || has_zero_uses (gimple_assign_lhs (stmt)))
		continue;
	      if (fold_stmt (&gsi))
		{
		  stmt = gsi_stmt (gsi);
		  update_stmt (stmt);
		}
	      if (gimple_assign_single_p (stmt)
		  && is_gimple_min_invariant (gimple_assign_rhs1 (stmt)))
		constants.safe_push (std::make_pair
				     (gimple_assign_lhs (stmt),
				      gimple_assign_rhs1 (stmt)));
	    }
	}
      for (auto &c : constants)
	if (!has_zero_uses (c.first))
	  {
	    replace_uses_by (c.first, c.second);
	    changed = true;
	  }
      /* Branches on what is now a constant go one way.  */
      free_dominance_info (CDI_DOMINATORS);
      free_dominance_info (CDI_POST_DOMINATORS);
      changed |= cleanup_tree_cfg ();
    }
}

/* If NODE does nothing but return a constant, the constant.  */

static tree
returns_only_constant (cgraph_node *node)
{
  tree value = NULL_TREE;
  basic_block bb;
  FOR_EACH_BB_FN (bb, DECL_STRUCT_FUNCTION (node->decl))
    for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);
	 gsi_next (&gsi))
      {
	gimple *stmt = gsi_stmt (gsi);
	if (is_gimple_debug (stmt) || gimple_clobber_p (stmt)
	    || gimple_code (stmt) == GIMPLE_PREDICT
	    || gimple_code (stmt) == GIMPLE_LABEL
	    || gimple_code (stmt) == GIMPLE_NOP)
	  continue;
	/* What is computed and not used.  */
	if (is_gimple_assign (stmt)
	    && TREE_CODE (gimple_assign_lhs (stmt)) == SSA_NAME
	    && has_zero_uses (gimple_assign_lhs (stmt))
	    && !gimple_has_side_effects (stmt)
	    && !gimple_vuse (stmt))
	  continue;
	greturn *ret = dyn_cast <greturn *> (stmt);
	tree val = ret ? gimple_return_retval (ret) : NULL_TREE;
	if (!ret || !val || !is_gimple_min_invariant (val)
	    || (value && !operand_equal_p (value, val)))
	  {
	    if (dump_file)
	      {
		fprintf (dump_file, "flag-versioning: %s is not a constant: ",
			 node->name ());
		print_gimple_stmt (dump_file, stmt, 0, TDF_SLIM);
	      }
	    return NULL_TREE;
	  }
	value = val;
      }
  return value;
}

/* Makes the version of NODE in which the flags in ASSUMED have their
   initial values.  Returns null if it is not right, with the flags that
   are to blame in BAD.  */

cgraph_node *
flag_versioning::make_version (cgraph_node *node, const flag_set &assumed,
			       flag_set *bad)
{
  cgraph_node *fast
    = node->create_version_clone_with_body (vNULL, NULL, NULL, NULL, NULL,
					    "unset");
  if (!fast)
    return NULL;
  fast->make_decl_local ();
  fast->externally_visible = false;
  fast->local = true;

  push_cfun (DECL_STRUCT_FUNCTION (fast->decl));
  basic_block bb;
  /* The flags are what they were initialized with.  */
  FOR_EACH_BB_FN (bb, cfun)
    for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);
	 gsi_next (&gsi))
      {
	gimple *stmt = gsi_stmt (gsi);
	tree flag = loaded_flag (stmt);
	if (flag && assumed.count (flag))
	  {
	    gimple_assign_set_rhs_from_tree (&gsi, initial_value (flag));
	    update_stmt (gsi_stmt (gsi));
	  }
      }
  fold_function ();

  /* Where a function that is called has a version for flags that are
     unset here, that is the one to call; one that only returns a constant
     is the constant.  */
  bool again = false;
  FOR_EACH_BB_FN (bb, cfun)
    for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);)
      {
	gcall *call = dyn_cast <gcall *> (gsi_stmt (gsi));
	cgraph_node *callee = call ? called_here (call) : NULL;
	auto it = callee ? versions.find (callee) : versions.end ();
	bool usable = it != versions.end ();
	if (usable)
	  for (tree flag : it->second.second)
	    usable &= assumed.count (flag) != 0;
	if (!usable)
	  {
	    gsi_next (&gsi);
	    continue;
	  }
	cgraph_node *version = it->second.first;
	tree cst = returns_only_constant (version);
	tree lhs = gimple_call_lhs (call);
	if (cst && (!lhs || TREE_CODE (lhs) == SSA_NAME))
	  {
	    if (lhs)
	      {
		/* The call no longer changes memory.  */
		tree vdef = gimple_vdef (call);
		unlink_stmt_vdef (call);
		gimple *set = gimple_build_assign
		  (lhs, fold_convert (TREE_TYPE (lhs), cst));
		gsi_replace (&gsi, set, true);
		if (vdef && TREE_CODE (vdef) == SSA_NAME)
		  release_ssa_name (vdef);
		gsi_next (&gsi);
	      }
	    else
	      {
		unlink_stmt_vdef (call);
		gsi_remove (&gsi, true);
		release_defs (call);
	      }
	    again = true;
	    continue;
	  }
	gimple_call_set_fndecl (call, version->decl);
	update_stmt (call);
	gsi_next (&gsi);
      }
  if (again)
    fold_function ();

  /* Nothing that is left may change a flag.  */
  FOR_EACH_BB_FN (bb, cfun)
    for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);
	 gsi_next (&gsi))
      {
	gimple *stmt = gsi_stmt (gsi);
	flag_set stores;
	if (tree flag = stored_flag (stmt))
	  stores.insert (flag);
	else if (gcall *call = dyn_cast <gcall *> (stmt))
	  call_stores (fast, call, &stores);
	for (tree flag : stores)
	  if (assumed.count (flag))
	    {
	      if (dump_file && !bad->count (flag))
		{
		  fprintf (dump_file, "flag-versioning: %s: may set %s: ",
			   node->name (), get_name (flag));
		  print_gimple_stmt (dump_file, stmt, 0, TDF_SLIM);
		}
	      bad->insert (flag);
	    }
      }
  update_ssa (TODO_update_ssa_only_virtuals);
  cgraph_edge::rebuild_edges ();
  free_dominance_info (CDI_DOMINATORS);
  free_dominance_info (CDI_POST_DOMINATORS);
  pop_cfun ();

  if (!bad->empty ())
    {
      fast->remove ();
      return NULL;
    }
  return fast;
}

/* Is NAME only tested: compared, or branched on, perhaps after a
   conversion or where paths join?  A counter is loaded too.  */

static bool
only_tested (tree name, int depth = 0)
{
  if (depth > 4)
    return false;
  use_operand_p use_p;
  imm_use_iterator iter;
  FOR_EACH_IMM_USE_FAST (use_p, iter, name)
    {
      gimple *stmt = USE_STMT (use_p);
      if (is_gimple_debug (stmt) || is_a <gcond *> (stmt)
	  || is_a <gswitch *> (stmt))
	continue;
      if (gphi *phi = dyn_cast <gphi *> (stmt))
	{
	  if (only_tested (gimple_phi_result (phi), depth + 1))
	    continue;
	  return false;
	}
      if (is_gimple_assign (stmt)
	  && TREE_CODE (gimple_assign_lhs (stmt)) == SSA_NAME)
	{
	  enum tree_code code = gimple_assign_rhs_code (stmt);
	  if (TREE_CODE_CLASS (code) == tcc_comparison)
	    continue;
	  if ((CONVERT_EXPR_CODE_P (code) || code == SSA_NAME
	       || code == BIT_AND_EXPR || code == BIT_IOR_EXPR
	       || code == BIT_XOR_EXPR || code == BIT_NOT_EXPR)
	      && only_tested (gimple_assign_lhs (stmt), depth + 1))
	    continue;
	}
      return false;
    }
  return true;
}

/* Makes NODE begin by calling FAST if the flags in ASSUMED are unset.  */

void
flag_versioning::enter (cgraph_node *node, cgraph_node *fast,
			const flag_set &assumed)
{
  push_cfun (DECL_STRUCT_FUNCTION (node->decl));
  free_dominance_info (CDI_DOMINATORS);
  free_dominance_info (CDI_POST_DOMINATORS);

  edge entry = single_succ_edge (ENTRY_BLOCK_PTR_FOR_FN (cfun));
  basic_block check = split_edge (entry);
  edge to_body = single_succ_edge (check);
  basic_block call_bb = create_empty_bb (check);
  if (current_loops)
    add_bb_to_loop (call_bb, check->loop_father);

  /* All the flags have their initial values.  */
  gimple_stmt_iterator gsi = gsi_last_bb (check);
  tree all = NULL_TREE;
  for (tree flag : assumed)
    {
      tree val = make_ssa_name (TREE_TYPE (flag));
      gsi_insert_after (&gsi, gimple_build_assign (val, flag), GSI_NEW_STMT);
      tree eq = make_ssa_name (boolean_type_node);
      gsi_insert_after (&gsi, gimple_build_assign (eq, EQ_EXPR, val,
						   initial_value (flag)),
			GSI_NEW_STMT);
      if (all)
	{
	  tree both = make_ssa_name (boolean_type_node);
	  gsi_insert_after (&gsi, gimple_build_assign (both, BIT_AND_EXPR,
						       all, eq),
			    GSI_NEW_STMT);
	  all = both;
	}
      else
	all = eq;
    }
  gsi_insert_after (&gsi, gimple_build_cond (NE_EXPR, all, boolean_false_node,
					     NULL_TREE, NULL_TREE),
		    GSI_NEW_STMT);
  to_body->flags = (to_body->flags & ~EDGE_FALLTHRU) | EDGE_FALSE_VALUE;
  to_body->probability = profile_probability::unlikely ();
  edge to_call = make_edge (check, call_bb, EDGE_TRUE_VALUE);
  to_call->probability = profile_probability::likely ();
  call_bb->count = check->count;

  /* Call the version with what this function was called with.  */
  auto_vec<tree> args;
  for (tree parm = DECL_ARGUMENTS (node->decl); parm; parm = DECL_CHAIN (parm))
    args.safe_push (is_gimple_reg (parm)
		    ? get_or_create_ssa_default_def (cfun, parm) : parm);
  gcall *call = gimple_build_call_vec (fast->decl, args);
  tree restype = TREE_TYPE (TREE_TYPE (node->decl));
  tree res = NULL_TREE;
  if (!VOID_TYPE_P (restype))
    {
      res = make_ssa_name (restype);
      gimple_call_set_lhs (call, res);
    }
  gsi = gsi_last_bb (call_bb);
  gsi_insert_after (&gsi, call, GSI_NEW_STMT);
  gsi_insert_after (&gsi, gimple_build_return (res), GSI_NEW_STMT);
  make_edge (call_bb, EXIT_BLOCK_PTR_FOR_FN (cfun), 0)->probability
    = profile_probability::always ();

  update_ssa (TODO_update_ssa_only_virtuals);
  cgraph_edge::rebuild_edges ();
  free_dominance_info (CDI_DOMINATORS);
  free_dominance_info (CDI_POST_DOMINATORS);
  pop_cfun ();
}

bool
flag_versioning::version (cgraph_node *node)
{
  function *fn = DECL_STRUCT_FUNCTION (node->decl);
  tree restype = TREE_TYPE (TREE_TYPE (node->decl));
  if (!tree_versionable_function_p (node->decl)
      || !opt_for_fn (node->decl, optimize)
      || (!VOID_TYPE_P (restype) && !is_gimple_reg_type (restype))
      || DECL_STATIC_CHAIN (node->decl))
    return false;

  /* The flags that it tests.  */
  flag_set assumed, loaded;
  basic_block bb;
  FOR_EACH_BB_FN (bb, fn)
    for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);
	 gsi_next (&gsi))
      {
	gimple *stmt = gsi_stmt (gsi);
	if (tree flag = loaded_flag (stmt))
	  if (flags.count (flag))
	    {
	      loaded.insert (flag);
	      if (only_tested (gimple_assign_lhs (stmt)))
		assumed.insert (flag);
	    }
	/* And the flags that the versions of what it calls are for.  */
	if (gcall *call = dyn_cast <gcall *> (stmt))
	  if (cgraph_node *callee = called_here (call))
	    {
	      auto it = versions.find (callee);
	      if (it != versions.end ())
		for (tree flag : it->second.second)
		  if (!loaded.count (flag) || assumed.count (flag))
		    assumed.insert (flag);
	    }
      }
  if (assumed.empty ())
    return false;

  bool to_enter = (loops_for_fn (fn) && number_of_loops (fn) > 2
		   && !stdarg_p (TREE_TYPE (node->decl)));

  cgraph_node *fast = NULL;
  while (!assumed.empty ())
    {
      flag_set bad;
      fast = make_version (node, assumed, &bad);
      if (fast || bad.empty ())
	break;
      for (tree flag : bad)
	assumed.erase (flag);
    }
  if (!fast)
    return false;

  unsigned calls = count_calls (fast);
  if (calls >= count_calls (node))
    {
      fast->remove ();
      return false;
    }

  /* Only for the flags that matter.  */
  if (assumed.size () > 1)
    {
      flag_set all = assumed;
      for (tree flag : all)
	{
	  flag_set fewer = assumed, bad;
	  fewer.erase (flag);
	  if (fewer.empty ())
	    break;
	  cgraph_node *other = make_version (node, fewer, &bad);
	  if (!other)
	    continue;
	  if (count_calls (other) == calls
	      && stores_of (other).size () <= stores_of (fast).size ())
	    {
	      fast->remove ();
	      fast = other;
	      assumed = fewer;
	    }
	  else
	    other->remove ();
	}
    }

  if (dump_file)
    {
      fprintf (dump_file, "flag-versioning: %s: a version for", node->name ());
      for (tree flag : assumed)
	fprintf (dump_file, " %s", get_name (flag));
      fprintf (dump_file, " unset: %u calls, %u left%s\n", count_calls (node),
	       calls, to_enter ? "" : " (for other versions to call)");
    }

  effects_of[fast].stores = stores_of (fast);
  versions[node] = std::make_pair (fast, assumed);
  if (to_enter)
    {
      enter (node, fast, assumed);
      made++;
    }
  return true;
}

unsigned
flag_versioning::run ()
{
  cgraph_node *node;
  FOR_EACH_DEFINED_FUNCTION (node)
    if (has_body_here (node))
      node->get_body ();

  find_flags ();
  if (flags.empty ())
    return 0;
  find_effects ();

  /* What a function calls first, so that its version can call theirs.  */
  auto_vec<cgraph_node *> order;
  std::set<cgraph_node *> visited;
  std::function<void (cgraph_node *)> visit = [&] (cgraph_node *n)
    {
      if (!has_body_here (n) || !visited.insert (n).second)
	return;
      for (cgraph_edge *e = n->callees; e; e = e->next_callee)
	visit (e->callee->ultimate_alias_target ());
      order.safe_push (n);
    };
  FOR_EACH_DEFINED_FUNCTION (node)
    visit (node);
  for (cgraph_node *n : order)
    version (n);

  /* The versions that nothing came to call.  */
  for (auto &v : versions)
    if (!v.second.first->callers)
      v.second.first->remove ();
  if (dump_file)
    fprintf (dump_file, "flag-versioning: %u functions enter a version\n",
	     made);
  return 0;
}

const pass_data pass_data_ipa_flag_versioning =
{
  SIMPLE_IPA_PASS, /* type */
  "flag-versioning", /* name */
  OPTGROUP_NONE, /* optinfo_flags */
  TV_IPA_FLAG_VERSIONING, /* tv_id */
  0, /* properties_required */
  0, /* properties_provided */
  0, /* properties_destroyed */
  0, /* todo_flags_start */
  0, /* todo_flags_finish */
};

class pass_ipa_flag_versioning : public simple_ipa_opt_pass
{
public:
  pass_ipa_flag_versioning (gcc::context *ctxt)
    : simple_ipa_opt_pass (pass_data_ipa_flag_versioning, ctxt)
  {}

  bool gate (function *) final override
  {
    return optimize && flag_lto_loop_fusion && !seen_error ();
  }

  unsigned int execute (function *) final override
  {
    flag_versioning fv;
    return fv.run ();
  }
}; // class pass_ipa_flag_versioning

} // anon namespace

simple_ipa_opt_pass *
make_pass_ipa_flag_versioning (gcc::context *ctxt)
{
  return new pass_ipa_flag_versioning (ctxt);
}

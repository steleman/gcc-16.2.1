/* Lay heap arrays of records out as records of arrays.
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

/* A heap array that the program uses as an array of records of K
   elements, element E of record C at index K * C + E, is laid out with
   the elements E of all the records next to one another: index
   E * F + C, for F records.  A loop over the records that reads and
   writes the same elements of each then walks a few arrays one element
   at a time and can be vectorized with plain loads and stores.

   Nothing in the program may see the difference, so every use of the
   memory has to be found and changed.  The pass is a late IPA pass: with
   -flto it sees one partition, and it does nothing unless everything it
   has to follow is local to that partition.

   1. Tracking.  From calls of malloc with a constant size, the set of
      SSA names that may point into such memory is closed over their
      uses: pointer arithmetic, PHIs, loads and stores of scalars that
      are not pointers, stores into static pointer variables that are
      only ever loaded and stored (which then hold such pointers only),
      arguments of local functions, returns from them, comparisons and
      free.  Anything else ends the attempt.  Allocations that meet are
      remapped together and must have one size.

   2. Addresses.  An address is taken apart into a base, a tracked name
      that is not pointer arithmetic, a constant, and a sum of names
      times constants.  A name is known to be a multiple of some number
      (an induction variable that starts at 0 and steps by 20 is a
      multiple of 20).  The greatest number that divides all the terms,
      and every constant by which a pointer is moved that is not an
      access, is the size of a record, RB.  The largest access is an
      element, EB.

   3. Remapping.  A base is a whole number of records from the start of
      its allocation and stays what it is: it now stands for the same
      number of elements from the start.  A pointer RB * C bytes from its
      base becomes one EB * C from it.  An access at RB * C + B bytes,
      B below RB, is to element E = B / EB of record C, and goes to
      EB * (E * F + C) + B % EB bytes from the base.  Seen from the start
      of the allocation that is a permutation of its elements.

   The record number C is computed by dividing the names of the address
   exactly: for an induction variable a second one is made that counts
   records, so no division is left in the program.  */

#define INCLUDE_MAP
#include "config.h"
#include "system.h"
#include "coretypes.h"
#include "backend.h"
#include "tree.h"
#include "gimple.h"
#include "tree-pass.h"
#include "ssa.h"
#include "cgraph.h"
#include "alias.h"
#include "fold-const.h"
#include "stor-layout.h"
#include "gimple-iterator.h"
#include "gimple-fold.h"
#include "gimple-walk.h"
#include "gimple-pretty-print.h"
#include "tree-cfg.h"
#include "tree-dfa.h"
#include "tree-phinodes.h"
#include "tree-ssanames.h"
#include "builtins.h"
#include "diagnostic-core.h"

namespace {

/* An address: BASE + CST + the sum of TERMS, each a name times a
   constant.  */

struct address
{
  tree base = NULL_TREE;
  HOST_WIDE_INT cst = 0;
  auto_vec<std::pair<tree, HOST_WIDE_INT>, 4> terms;

  void add_term (tree name, HOST_WIDE_INT coef)
  {
    for (auto &t : terms)
      if (t.first == name)
	{
	  t.second += coef;
	  return;
	}
    terms.safe_push (std::make_pair (name, coef));
  }
};

/* Somewhere a tracked pointer is used.  */

enum site_kind
{
  SITE_LOAD,		/* The right-hand side of STMT reads through it.  */
  SITE_STORE,		/* The left-hand side of STMT writes through it.  */
  SITE_OPERAND,		/* Operand OP of STMT is the pointer.  */
  SITE_PHI_ARG		/* Argument OP of the PHI STMT is the pointer.  */
};

struct site
{
  cgraph_node *node;
  gimple *stmt;
  site_kind kind;
  unsigned op;
  /* For accesses, the size of the scalar.  */
  HOST_WIDE_INT size;
};

/* One attempt: the allocations that have to be remapped together.  */

class remapper
{
public:
  bool run (cgraph_node *node, gcall *seed, bool only_marked);
  hash_set<gimple *> seeds;

private:
  bool fail (const char *why, gimple *stmt = NULL)
  {
    if (dump_file)
      {
	fprintf (dump_file, "remap-arrays: no: %s", why);
	if (stmt)
	  {
	    fprintf (dump_file, ": ");
	    print_gimple_stmt (dump_file, stmt, 0, TDF_SLIM);
	  }
	else
	  fprintf (dump_file, "\n");
      }
    return false;
  }

  bool tracked_p (tree t) { return TREE_CODE (t) == SSA_NAME && tracked.contains (t); }
  static bool null_p (tree t) { return integer_zerop (t); }

  void track (cgraph_node *node, tree name)
  {
    if (TREE_CODE (name) == SSA_NAME && !tracked.add (name))
      worklist.safe_push (std::make_pair (node, name));
  }

  bool add_seed (cgraph_node *node, gimple *stmt);
  bool add_slot (tree decl);
  bool add_slot_param (cgraph_node *node, unsigned arg, gimple *why);
  bool add_param (gimple *call, unsigned arg);
  bool add_return (cgraph_node *node);
  bool require (cgraph_node *node, tree t, gimple *stmt, bool *changed);
  bool visit_uses (cgraph_node *node, tree name);
  bool close ();

  tree access_base (tree ref, address *addr);
  bool expand_offset (tree expr, HOST_WIDE_INT coef, address *addr, int depth);
  bool expand_pointer (tree ptr, address *addr);
  bool site_address (const site &s, address *addr);
  HOST_WIDE_INT multiple (cgraph_node *node, tree t);
  void compute_multiples (cgraph_node *node);
  bool can_divide (cgraph_node *node, tree t, HOST_WIDE_INT q,
		   hash_set<tree> *visiting, int depth);
  tree divide (cgraph_node *node, tree t, HOST_WIDE_INT q);
  bool collect_sites ();
  bool plan ();
  tree remapped (cgraph_node *node, const address &addr, bool access,
		 tree type, gimple_seq *seq);
  void rewrite ();

  HOST_WIDE_INT alloc_bytes = 0;
  hash_set<tree> tracked;
  auto_vec<std::pair<cgraph_node *, tree> > worklist;
  /* Static variables that hold tracked pointers.  */
  auto_vec<tree> slots;
  /* Parameters that are the address of such a variable at every call,
     and their names.  */
  auto_vec<std::pair<cgraph_node *, unsigned> > slot_params;
  hash_set<tree> slot_pointers;
  /* Functions that return tracked pointers.  */
  auto_vec<cgraph_node *> returning;
  /* Parameters that are tracked pointers.  */
  auto_vec<std::pair<cgraph_node *, unsigned> > params;
  /* Values that have to be tracked or null, with where they are.  */
  auto_vec<std::pair<cgraph_node *, gimple *> > joins;
  auto_vec<site> sites;
  /* For each function, what each of its names is a multiple of.  */
  std::map<cgraph_node *, vec<HOST_WIDE_INT> > multiples;
  std::map<std::pair<tree, HOST_WIDE_INT>, tree> quotients;

  HOST_WIDE_INT record_bytes = 0, element_bytes = 0, records = 0;
};

/* The functions whose bodies are here and can be looked at.  */

static bool
has_body_here (cgraph_node *node)
{
  return (node->has_gimple_body_p () && !node->in_other_partition
	  && !node->inlined_to && !node->clone_of && !node->alias
	  && !node->thunk);
}

/* Nothing outside this partition calls NODE or takes its address.  */

static bool
local_function_p (cgraph_node *node)
{
  return (has_body_here (node) && !node->externally_visible
	  && !node->address_taken && !node->used_from_other_partition
	  && !node->force_output && !DECL_EXTERNAL (node->decl)
	  && !stdarg_p (TREE_TYPE (node->decl)));
}

bool
remapper::add_seed (cgraph_node *node, gimple *stmt)
{
  if (seeds.contains (stmt))
    return true;
  if (!gimple_call_builtin_p (stmt, BUILT_IN_MALLOC)
      || !gimple_call_lhs (stmt)
      || TREE_CODE (gimple_call_lhs (stmt)) != SSA_NAME)
    return fail ("not an allocation that is understood", stmt);
  tree size = gimple_call_arg (stmt, 0);
  if (!tree_fits_shwi_p (size) || tree_to_shwi (size) <= 0)
    return fail ("the size of the allocation is not a constant", stmt);
  if (alloc_bytes && alloc_bytes != tree_to_shwi (size))
    return fail ("allocations of different sizes meet", stmt);
  alloc_bytes = tree_to_shwi (size);
  seeds.add (stmt);
  track (node, gimple_call_lhs (stmt));
  return true;
}

/* Counts the mentions of a declaration in the operands of a
   statement.  */

struct mention_info
{
  tree decl;
  unsigned count;
};

static tree
count_mentions (tree *tp, int *, void *data)
{
  walk_stmt_info *wi = (walk_stmt_info *) data;
  mention_info *mi = (mention_info *) wi->info;
  if (*tp == mi->decl)
    mi->count++;
  return NULL_TREE;
}

/* If T is the address of a variable, the variable.  */

static tree
address_of_var (tree t)
{
  if (TREE_CODE (t) == ADDR_EXPR && VAR_P (TREE_OPERAND (t, 0)))
    return TREE_OPERAND (t, 0);
  return NULL_TREE;
}

/* If REF is a whole static variable, also read or written as a pointer
   of another type, the variable.  */

static tree
slot_of (tree ref)
{
  if (VAR_P (ref))
    return ref;
  if (TREE_CODE (ref) == MEM_REF
      && integer_zerop (TREE_OPERAND (ref, 1))
      && POINTER_TYPE_P (TREE_TYPE (ref))
      && address_of_var (TREE_OPERAND (ref, 0))
      && POINTER_TYPE_P (TREE_TYPE (address_of_var (TREE_OPERAND (ref, 0)))))
    return address_of_var (TREE_OPERAND (ref, 0));
  return NULL_TREE;
}

/* REF is what the pointer NAME points to, whole.  */

static bool
deref_of (tree ref, tree name)
{
  return (TREE_CODE (ref) == MEM_REF && TREE_OPERAND (ref, 0) == name
	  && integer_zerop (TREE_OPERAND (ref, 1)));
}

bool
remapper::add_slot (tree decl)
{
  if (slots.contains (decl))
    return true;
  if (!VAR_P (decl) || !is_global_var (decl)
      || !POINTER_TYPE_P (TREE_TYPE (decl))
      || TREE_THIS_VOLATILE (decl) || DECL_EXTERNAL (decl))
    return fail ("a pointer is stored where it cannot be followed");
  varpool_node *vnode = varpool_node::get (decl);
  if (!vnode || vnode->externally_visible || vnode->used_from_other_partition
      || vnode->in_other_partition || vnode->force_output || vnode->alias
      || (DECL_INITIAL (decl) && !integer_zerop (DECL_INITIAL (decl))))
    return fail ("a pointer is stored in a variable that others may see");
  slots.safe_push (decl);

  /* It is only ever loaded and stored, whole.  */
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
	    if (gimple_assign_single_p (stmt)
		&& slot_of (gimple_assign_rhs1 (stmt)) == decl
		&& TREE_CODE (gimple_assign_lhs (stmt)) == SSA_NAME
		&& POINTER_TYPE_P (TREE_TYPE (gimple_assign_lhs (stmt))))
	      {
		track (node, gimple_assign_lhs (stmt));
		continue;
	      }
	    if (gimple_assign_single_p (stmt)
		&& slot_of (gimple_assign_lhs (stmt)) == decl
		&& (TREE_CODE (gimple_assign_rhs1 (stmt)) == SSA_NAME
		    || null_p (gimple_assign_rhs1 (stmt))))
	      {
		joins.safe_push (std::make_pair (node, stmt));
		continue;
	      }
	    /* Its address may go to a local function that only loads and
	       stores through it.  */
	    unsigned allowed = 0;
	    if (gcall *call = dyn_cast <gcall *> (stmt))
	      for (unsigned i = 0; i < gimple_call_num_args (call); ++i)
		if (address_of_var (gimple_call_arg (call, i)) == decl)
		  {
		    tree fndecl = gimple_call_fndecl (call);
		    cgraph_node *callee
		      = fndecl ? cgraph_node::get (fndecl) : NULL;
		    if (!callee || !add_slot_param (callee, i, stmt))
		      return fail ("the address of a pointer variable is "
				   "used", stmt);
		    allowed++;
		  }
	    struct walk_stmt_info wi;
	    memset (&wi, 0, sizeof (wi));
	    mention_info mi = { decl, 0 };
	    wi.info = &mi;
	    walk_gimple_op (stmt, count_mentions, &wi);
	    if (mi.count > allowed)
	      return fail ("the address of a pointer variable is used", stmt);
	  }
    }
  return true;
}

/* Parameter ARG of NODE is the address of a variable that holds tracked
   pointers: at every call, and it is only loaded and stored through.  */

bool
remapper::add_slot_param (cgraph_node *node, unsigned arg, gimple *why)
{
  for (auto &p : slot_params)
    if (p.first == node && p.second == arg)
      return true;
  if (!local_function_p (node))
    return fail ("the address of a pointer variable goes to a function "
		 "that others may call", why);
  tree parm = DECL_ARGUMENTS (node->decl);
  for (unsigned i = 0; parm && i < arg; ++i)
    parm = DECL_CHAIN (parm);
  if (!parm || !POINTER_TYPE_P (TREE_TYPE (parm))
      || !POINTER_TYPE_P (TREE_TYPE (TREE_TYPE (parm)))
      || !is_gimple_reg (parm))
    return fail ("a parameter that is not understood", why);
  slot_params.safe_push (std::make_pair (node, arg));

  for (cgraph_edge *e = node->callers; e; e = e->next_caller)
    {
      if (!e->call_stmt || !has_body_here (e->caller)
	  || gimple_call_num_args (e->call_stmt) <= arg)
	return fail ("a call that is not understood", e->call_stmt);
      tree var = address_of_var (gimple_call_arg (e->call_stmt, arg));
      if (!var || !add_slot (var))
	return fail ("a call does not pass the address of a pointer "
		     "variable", e->call_stmt);
    }

  tree name = ssa_default_def (DECL_STRUCT_FUNCTION (node->decl), parm);
  if (!name)
    return true;
  slot_pointers.add (name);
  use_operand_p use_p;
  imm_use_iterator iter;
  FOR_EACH_IMM_USE_FAST (use_p, iter, name)
    {
      gimple *stmt = USE_STMT (use_p);
      if (is_gimple_debug (stmt))
	continue;
      if (gimple_assign_single_p (stmt)
	  && deref_of (gimple_assign_rhs1 (stmt), name)
	  && TREE_CODE (gimple_assign_lhs (stmt)) == SSA_NAME
	  && POINTER_TYPE_P (TREE_TYPE (gimple_assign_lhs (stmt))))
	track (node, gimple_assign_lhs (stmt));
      else if (gimple_assign_single_p (stmt)
	       && deref_of (gimple_assign_lhs (stmt), name)
	       && (TREE_CODE (gimple_assign_rhs1 (stmt)) == SSA_NAME
		   || null_p (gimple_assign_rhs1 (stmt))))
	joins.safe_push (std::make_pair (node, stmt));
      else
	return fail ("the address of a pointer variable is used", stmt);
    }
  return true;
}

/* Argument ARG of CALL is tracked: so is the parameter.  */

bool
remapper::add_param (gimple *call, unsigned arg)
{
  tree fndecl = gimple_call_fndecl (call);
  cgraph_node *callee = fndecl ? cgraph_node::get (fndecl) : NULL;
  if (!callee || !local_function_p (callee))
    return fail ("a pointer goes to a function that others may call", call);
  for (auto &p : params)
    if (p.first == callee && p.second == arg)
      return true;
  tree parm = DECL_ARGUMENTS (callee->decl);
  for (unsigned i = 0; parm && i < arg; ++i)
    parm = DECL_CHAIN (parm);
  if (!parm || !POINTER_TYPE_P (TREE_TYPE (parm))
      || !is_gimple_reg (parm))
    return fail ("a pointer goes to a parameter that is not understood",
		 call);
  params.safe_push (std::make_pair (callee, arg));
  tree name = ssa_default_def (DECL_STRUCT_FUNCTION (callee->decl), parm);
  if (name)
    track (callee, name);
  /* Every call passes such a pointer.  */
  for (cgraph_edge *e = callee->callers; e; e = e->next_caller)
    {
      if (!e->call_stmt || !has_body_here (e->caller)
	  || gimple_call_num_args (e->call_stmt) <= arg)
	return fail ("a call that is not understood", e->call_stmt);
      joins.safe_push (std::make_pair (e->caller, (gimple *) e->call_stmt));
    }
  return true;
}

bool
remapper::add_return (cgraph_node *node)
{
  if (returning.contains (node))
    return true;
  if (!local_function_p (node))
    return fail ("a pointer is returned by a function that others may call");
  returning.safe_push (node);
  for (cgraph_edge *e = node->callers; e; e = e->next_caller)
    {
      if (!e->call_stmt || !has_body_here (e->caller))
	return fail ("a call that is not understood", e->call_stmt);
      if (tree lhs = gimple_call_lhs (e->call_stmt))
	{
	  if (TREE_CODE (lhs) != SSA_NAME)
	    return fail ("a returned pointer is not kept in a register",
			 e->call_stmt);
	  track (e->caller, lhs);
	}
    }
  basic_block bb;
  FOR_EACH_BB_FN (bb, DECL_STRUCT_FUNCTION (node->decl))
    if (greturn *ret = safe_dyn_cast <greturn *> (*gsi_last_bb (bb)))
      joins.safe_push (std::make_pair (node, (gimple *) ret));
  return true;
}

/* If REF is a load or a store through a tracked pointer, returns the
   pointer; ADDR, if given, gets what is added to it.  */

tree
remapper::access_base (tree ref, address *addr)
{
  while (TREE_CODE (ref) == ARRAY_REF)
    {
      tree low = array_ref_low_bound (ref);
      tree size = array_ref_element_size (ref);
      if (!integer_zerop (low) || !tree_fits_shwi_p (size))
	return NULL_TREE;
      if (addr && !expand_offset (TREE_OPERAND (ref, 1), tree_to_shwi (size),
				  addr, 0))
	return NULL_TREE;
      ref = TREE_OPERAND (ref, 0);
    }
  if (TREE_CODE (ref) != MEM_REF
      || TREE_CODE (TREE_OPERAND (ref, 0)) != SSA_NAME)
    return NULL_TREE;
  /* The offset is a signed number in a pointer type.  */
  if (addr)
    addr->cst += mem_ref_offset (ref).force_shwi ().to_constant ();
  return TREE_OPERAND (ref, 0);
}

/* The base of the reference REF if it is any kind of reference to
   memory through an SSA name.  */

static tree
any_base (tree ref)
{
  while (handled_component_p (ref))
    ref = TREE_OPERAND (ref, 0);
  if ((TREE_CODE (ref) == MEM_REF || TREE_CODE (ref) == TARGET_MEM_REF)
      && TREE_CODE (TREE_OPERAND (ref, 0)) == SSA_NAME)
    return TREE_OPERAND (ref, 0);
  return NULL_TREE;
}

/* A scalar that is not a pointer.  */

static bool
element_type_p (tree type)
{
  return (is_gimple_reg_type (type) && !POINTER_TYPE_P (type)
	  && !VECTOR_TYPE_P (type) && TREE_CODE (type) != COMPLEX_TYPE
	  && tree_fits_shwi_p (TYPE_SIZE_UNIT (type)));
}

bool
remapper::visit_uses (cgraph_node *node, tree name)
{
  use_operand_p use_p;
  imm_use_iterator iter;
  FOR_EACH_IMM_USE_FAST (use_p, iter, name)
    {
      gimple *stmt = USE_STMT (use_p);
      if (is_gimple_debug (stmt))
	continue;

      if (gphi *phi = dyn_cast <gphi *> (stmt))
	{
	  track (node, gimple_phi_result (phi));
	  joins.safe_push (std::make_pair (node, stmt));
	}
      else if (gassign *assign = dyn_cast <gassign *> (stmt))
	{
	  tree lhs = gimple_assign_lhs (assign);
	  tree rhs1 = gimple_assign_rhs1 (assign);
	  enum tree_code code = gimple_assign_rhs_code (assign);
	  if (code == POINTER_PLUS_EXPR && rhs1 == name)
	    track (node, lhs);
	  else if ((code == SSA_NAME || CONVERT_EXPR_CODE_P (code))
		   && rhs1 == name)
	    {
	      if (TREE_CODE (lhs) == SSA_NAME
		  && POINTER_TYPE_P (TREE_TYPE (lhs)))
		track (node, lhs);
	      else if (slot_of (lhs))
		{
		  if (!add_slot (slot_of (lhs)))
		    return false;
		}
	      else if (TREE_CODE (lhs) == MEM_REF
		       && integer_zerop (TREE_OPERAND (lhs, 1))
		       && TREE_CODE (TREE_OPERAND (lhs, 0)) == SSA_NAME
		       && SSA_NAME_IS_DEFAULT_DEF (TREE_OPERAND (lhs, 0))
		       && SSA_NAME_VAR (TREE_OPERAND (lhs, 0))
		       && TREE_CODE (SSA_NAME_VAR (TREE_OPERAND (lhs, 0)))
			  == PARM_DECL)
		{
		  /* Through a parameter: the address of such a variable.  */
		  tree parm = SSA_NAME_VAR (TREE_OPERAND (lhs, 0));
		  unsigned i = 0;
		  for (tree p = DECL_ARGUMENTS (node->decl); p && p != parm;
		       p = DECL_CHAIN (p))
		    ++i;
		  if (!add_slot_param (node, i, stmt))
		    return false;
		}
	      else
		return fail ("a pointer is stored or converted", stmt);
	    }
	  else if (code == ADDR_EXPR
		   && TREE_CODE (TREE_OPERAND (rhs1, 0)) == MEM_REF
		   && TREE_OPERAND (TREE_OPERAND (rhs1, 0), 0) == name)
	    track (node, lhs);
	  else if (TREE_CODE_CLASS (code) == tcc_comparison)
	    joins.safe_push (std::make_pair (node, stmt));
	  else if (gimple_assign_single_p (assign)
		   && access_base (rhs1, NULL) == name
		   && TREE_CODE (lhs) == SSA_NAME
		   && element_type_p (TREE_TYPE (rhs1))
		   && !TREE_THIS_VOLATILE (rhs1))
	    ;
	  else if (gimple_assign_single_p (assign)
		   && access_base (lhs, NULL) == name
		   && element_type_p (TREE_TYPE (lhs))
		   && !TREE_THIS_VOLATILE (lhs)
		   && rhs1 != name)
	    ;
	  else
	    return fail ("a use of a pointer that is not understood", stmt);
	}
      else if (is_a <gcond *> (stmt))
	joins.safe_push (std::make_pair (node, stmt));
      else if (gcall *call = dyn_cast <gcall *> (stmt))
	{
	  bool found = false;
	  for (unsigned i = 0; i < gimple_call_num_args (call); ++i)
	    if (gimple_call_arg (call, i) == name)
	      {
		found = true;
		if (gimple_call_builtin_p (call, BUILT_IN_FREE))
		  continue;
		if (!add_param (call, i))
		  return false;
	      }
	  if (!found)
	    return fail ("a use of a pointer in a call that is not "
			 "understood", stmt);
	}
      else if (is_a <greturn *> (stmt))
	{
	  if (!add_return (node))
	    return false;
	}
      else
	return fail ("a use of a pointer that is not understood", stmt);
    }
  return true;
}

/* T has to be a tracked pointer or null for the others to be: true if it
   is, or becomes one as a further allocation.  */

bool
remapper::require (cgraph_node *node, tree t, gimple *stmt, bool *changed)
{
  if (null_p (t) || tracked_p (t))
    return true;
  /* Another allocation, perhaps moved: it is remapped with the others.  */
  tree p = t;
  for (int depth = 0; depth < 16 && TREE_CODE (p) == SSA_NAME; ++depth)
    {
      gimple *def = SSA_NAME_DEF_STMT (p);
      if (gimple_call_builtin_p (def, BUILT_IN_MALLOC))
	{
	  if (!add_seed (node, def))
	    return false;
	  *changed = true;
	  return true;
	}
      if (is_gimple_assign (def)
	  && (gimple_assign_rhs_code (def) == POINTER_PLUS_EXPR
	      || gimple_assign_rhs_code (def) == SSA_NAME
	      || CONVERT_EXPR_CODE_P (gimple_assign_rhs_code (def))))
	p = gimple_assign_rhs1 (def);
      else
	break;
    }
  return fail ("a pointer meets something that is not one of these arrays",
	       stmt);
}

bool
remapper::close ()
{
  bool changed = true;
  while (changed)
    {
      while (!worklist.is_empty ())
	{
	  std::pair<cgraph_node *, tree> w = worklist.pop ();
	  if (!visit_uses (w.first, w.second))
	    return false;
	}
      changed = false;
      /* Whatever meets a tracked pointer is one, or null.  */
      for (unsigned i = 0; i < joins.length (); ++i)
	{
	  cgraph_node *node = joins[i].first;
	  gimple *stmt = joins[i].second;
	  if (gphi *phi = dyn_cast <gphi *> (stmt))
	    {
	      for (unsigned a = 0; a < gimple_phi_num_args (phi); ++a)
		if (!require (node, gimple_phi_arg_def (phi, a), stmt,
			      &changed))
		  return false;
	    }
	  else if (is_gimple_assign (stmt)
		   && TREE_CODE_CLASS (gimple_assign_rhs_code (stmt))
		      == tcc_comparison)
	    {
	      if (!require (node, gimple_assign_rhs1 (stmt), stmt, &changed)
		  || !require (node, gimple_assign_rhs2 (stmt), stmt,
			       &changed))
		return false;
	    }
	  else if (is_gimple_assign (stmt))
	    {
	      /* A store into a variable that holds such pointers.  */
	      if (!require (node, gimple_assign_rhs1 (stmt), stmt, &changed))
		return false;
	    }
	  else if (gcond *cond = dyn_cast <gcond *> (stmt))
	    {
	      if (!require (node, gimple_cond_lhs (cond), stmt, &changed)
		  || !require (node, gimple_cond_rhs (cond), stmt, &changed))
		return false;
	    }
	  else if (greturn *ret = dyn_cast <greturn *> (stmt))
	    {
	      tree val = gimple_return_retval (ret);
	      if (!val || !require (node, val, stmt, &changed))
		return false;
	    }
	  else if (gcall *call = dyn_cast <gcall *> (stmt))
	    {
	      cgraph_node *callee = cgraph_node::get (gimple_call_fndecl (call));
	      for (auto &p : params)
		if (p.first == callee
		    && !require (node, gimple_call_arg (call, p.second), stmt,
				 &changed))
		  return false;
	    }
	}
      if (!worklist.is_empty ())
	changed = true;
    }
  return true;
}

/* Adds COEF times the integer EXPR to ADDR.  */

bool
remapper::expand_offset (tree expr, HOST_WIDE_INT coef, address *addr,
			 int depth)
{
  if (TREE_CODE (expr) == INTEGER_CST)
    {
      addr->cst += coef * (HOST_WIDE_INT) TREE_INT_CST_LOW (expr);
      return true;
    }
  if (TREE_CODE (expr) != SSA_NAME || depth > 64)
    return false;
  gimple *def = SSA_NAME_DEF_STMT (expr);
  tree type = TREE_TYPE (expr);
  /* Arithmetic that does not wrap, or wraps as addresses do.  */
  bool linear = (INTEGRAL_TYPE_P (type)
		 && (TYPE_OVERFLOW_UNDEFINED (type)
		     || TYPE_PRECISION (type) >= TYPE_PRECISION (sizetype)));
  if (is_gimple_assign (def) && linear)
    {
      tree a = gimple_assign_rhs1 (def);
      tree b = (gimple_num_ops (def) > 2 ? gimple_assign_rhs2 (def)
		: NULL_TREE);
      switch (gimple_assign_rhs_code (def))
	{
	case PLUS_EXPR:
	  return (expand_offset (a, coef, addr, depth + 1)
		  && expand_offset (b, coef, addr, depth + 1));
	case MINUS_EXPR:
	  return (expand_offset (a, coef, addr, depth + 1)
		  && expand_offset (b, -coef, addr, depth + 1));
	case NEGATE_EXPR:
	  return expand_offset (a, -coef, addr, depth + 1);
	case MULT_EXPR:
	  if (tree_fits_shwi_p (b))
	    return expand_offset (a, coef * tree_to_shwi (b), addr, depth + 1);
	  if (TREE_CODE (b) == INTEGER_CST)
	    return expand_offset (a, coef * (HOST_WIDE_INT)
				  TREE_INT_CST_LOW (b), addr, depth + 1);
	  break;
	case LSHIFT_EXPR:
	  if (tree_fits_uhwi_p (b) && tree_to_uhwi (b) < 62)
	    return expand_offset (a, coef * (HOST_WIDE_INT_1 << tree_to_uhwi (b)),
				  addr, depth + 1);
	  break;
	case SSA_NAME:
	  return expand_offset (a, coef, addr, depth + 1);
	CASE_CONVERT:
	  {
	    tree inner = TREE_TYPE (a);
	    if (INTEGRAL_TYPE_P (inner)
		&& (TYPE_PRECISION (inner) >= TYPE_PRECISION (type)
		    || !TYPE_UNSIGNED (inner)))
	      return expand_offset (a, coef, addr, depth + 1);
	    break;
	  }
	default:
	  break;
	}
    }
  addr->add_term (expr, coef);
  return addr->terms.length () <= 16;
}

/* Takes the pointer PTR apart into ADDR.  */

bool
remapper::expand_pointer (tree ptr, address *addr)
{
  for (int depth = 0; depth < 64; ++depth)
    {
      if (TREE_CODE (ptr) != SSA_NAME)
	break;
      gimple *def = SSA_NAME_DEF_STMT (ptr);
      if (!is_gimple_assign (def))
	break;
      enum tree_code code = gimple_assign_rhs_code (def);
      tree rhs1 = gimple_assign_rhs1 (def);
      if (code == POINTER_PLUS_EXPR)
	{
	  if (!expand_offset (gimple_assign_rhs2 (def), 1, addr, 0))
	    return false;
	  ptr = rhs1;
	}
      else if ((code == SSA_NAME || CONVERT_EXPR_CODE_P (code))
	       && POINTER_TYPE_P (TREE_TYPE (rhs1)))
	ptr = rhs1;
      else if (code == ADDR_EXPR
	       && TREE_CODE (TREE_OPERAND (rhs1, 0)) == MEM_REF)
	{
	  addr->cst += mem_ref_offset (TREE_OPERAND (rhs1, 0)).force_shwi ().to_constant ();
	  ptr = TREE_OPERAND (TREE_OPERAND (rhs1, 0), 0);
	}
      else
	break;
    }
  addr->base = ptr;
  return true;
}

/* The pointer at site S.  */

static tree *
site_operand (const site &s)
{
  switch (s.kind)
    {
    case SITE_LOAD:
      return gimple_assign_rhs1_ptr (s.stmt);
    case SITE_STORE:
      return gimple_assign_lhs_ptr (s.stmt);
    case SITE_OPERAND:
      return gimple_op_ptr (s.stmt, s.op);
    case SITE_PHI_ARG:
      return gimple_phi_arg_def_ptr (as_a <gphi *> (s.stmt), s.op);
    }
  gcc_unreachable ();
}

bool
remapper::site_address (const site &s, address *addr)
{
  tree op = *site_operand (s);
  if (s.kind == SITE_LOAD || s.kind == SITE_STORE)
    {
      op = access_base (op, addr);
      if (!op)
	return false;
    }
  return expand_pointer (op, addr);
}

/* What each integer name of NODE is known to be a multiple of; 0 for
   zero, a multiple of everything.  */

void
remapper::compute_multiples (cgraph_node *node)
{
  function *fn = DECL_STRUCT_FUNCTION (node->decl);
  vec<HOST_WIDE_INT> &m = multiples[node];
  m.create (SSANAMES (fn)->length ());
  m.safe_grow_cleared (SSANAMES (fn)->length ());
  const HOST_WIDE_INT limit = HOST_WIDE_INT_1 << 40;

  auto value = [&] (tree t) -> HOST_WIDE_INT
    {
      if (TREE_CODE (t) == INTEGER_CST)
	{
	  if (!tree_fits_shwi_p (t))
	    return 1;
	  HOST_WIDE_INT v = absu_hwi (tree_to_shwi (t));
	  return v > limit ? 1 : v;
	}
      if (TREE_CODE (t) == SSA_NAME
	  && SSA_NAME_VERSION (t) < m.length ())
	return m[SSA_NAME_VERSION (t)];
      return 1;
    };

  /* From the best that could be, down.  */
  bool changed = true;
  while (changed)
    {
      changed = false;
      unsigned i;
      tree name;
      FOR_EACH_SSA_NAME (i, name, fn)
	{
	  if (i >= m.length () || !INTEGRAL_TYPE_P (TREE_TYPE (name))
	      || virtual_operand_p (name))
	    continue;
	  gimple *def = SSA_NAME_DEF_STMT (name);
	  tree type = TREE_TYPE (name);
	  bool exact = (TYPE_OVERFLOW_UNDEFINED (type)
			|| TYPE_PRECISION (type) >= TYPE_PRECISION (sizetype));
	  HOST_WIDE_INT v = 1;
	  if (gphi *phi = dyn_cast <gphi *> (def))
	    {
	      v = 0;
	      for (unsigned a = 0; a < gimple_phi_num_args (phi); ++a)
		v = gcd (v, value (gimple_phi_arg_def (phi, a)));
	    }
	  else if (is_gimple_assign (def) && exact)
	    {
	      tree a = gimple_assign_rhs1 (def);
	      tree b = (gimple_num_ops (def) > 2 ? gimple_assign_rhs2 (def)
			: NULL_TREE);
	      switch (gimple_assign_rhs_code (def))
		{
		case PLUS_EXPR:
		case MINUS_EXPR:
		  v = gcd (value (a), value (b));
		  break;
		case NEGATE_EXPR:
		case SSA_NAME:
		  v = value (a);
		  break;
		case MULT_EXPR:
		  {
		    HOST_WIDE_INT x = value (a), y = value (b);
		    v = (x == 0 || y == 0 ? 0
			 : x > limit / y ? x : x * y);
		    break;
		  }
		case LSHIFT_EXPR:
		  {
		    HOST_WIDE_INT x = value (a);
		    if (tree_fits_uhwi_p (b) && tree_to_uhwi (b) < 30)
		      v = x > (limit >> tree_to_uhwi (b)) ? x
			  : x << tree_to_uhwi (b);
		    else
		      v = x;
		    break;
		  }
		CASE_CONVERT:
		  {
		    tree inner = TREE_TYPE (a);
		    if (INTEGRAL_TYPE_P (inner)
			&& (TYPE_PRECISION (inner) >= TYPE_PRECISION (type)
			    || !TYPE_UNSIGNED (inner)))
		      v = value (a);
		    break;
		  }
		default:
		  break;
		}
	    }
	  if (v != m[i])
	    {
	      m[i] = v;
	      changed = true;
	    }
	}
    }
}

HOST_WIDE_INT
remapper::multiple (cgraph_node *node, tree t)
{
  if (TREE_CODE (t) == INTEGER_CST)
    return tree_fits_shwi_p (t) ? absu_hwi (tree_to_shwi (t)) : 1;
  if (multiples.find (node) == multiples.end ())
    compute_multiples (node);
  vec<HOST_WIDE_INT> &m = multiples[node];
  if (TREE_CODE (t) == SSA_NAME && SSA_NAME_VERSION (t) < m.length ())
    return m[SSA_NAME_VERSION (t)];
  return 1;
}

/* Can T, a multiple of Q, be divided by it without a division?  */

bool
remapper::can_divide (cgraph_node *node, tree t, HOST_WIDE_INT q,
		      hash_set<tree> *visiting, int depth)
{
  if (q == 1)
    return true;
  HOST_WIDE_INT m = multiple (node, t);
  if (m % q != 0 || depth > 64)
    return false;
  if (TREE_CODE (t) == INTEGER_CST)
    return true;
  if (visiting->add (t))
    return true;
  gimple *def = SSA_NAME_DEF_STMT (t);
  if (gphi *phi = dyn_cast <gphi *> (def))
    {
      for (unsigned a = 0; a < gimple_phi_num_args (phi); ++a)
	if (!can_divide (node, gimple_phi_arg_def (phi, a), q, visiting,
			 depth + 1))
	  return false;
      return true;
    }
  if (!is_gimple_assign (def))
    return false;
  tree a = gimple_assign_rhs1 (def);
  tree b = gimple_num_ops (def) > 2 ? gimple_assign_rhs2 (def) : NULL_TREE;
  switch (gimple_assign_rhs_code (def))
    {
    case PLUS_EXPR:
    case MINUS_EXPR:
      return (can_divide (node, a, q, visiting, depth + 1)
	      && can_divide (node, b, q, visiting, depth + 1));
    case NEGATE_EXPR:
    case SSA_NAME:
    CASE_CONVERT:
      return (INTEGRAL_TYPE_P (TREE_TYPE (a))
	      && can_divide (node, a, q, visiting, depth + 1));
    case MULT_EXPR:
      if (tree_fits_shwi_p (b) && tree_to_shwi (b) != 0)
	{
	  HOST_WIDE_INT g = gcd (absu_hwi (tree_to_shwi (b)), q);
	  return can_divide (node, a, q / g, visiting, depth + 1);
	}
      return false;
    default:
      return false;
    }
}

/* T / Q, which is exact, as a value of T's type.  New statements go
   after the ones that define what they divide.  */

tree
remapper::divide (cgraph_node *node, tree t, HOST_WIDE_INT q)
{
  if (q == 1)
    return t;
  tree type = TREE_TYPE (t);
  if (TREE_CODE (t) == INTEGER_CST)
    return build_int_cst (type, tree_to_shwi (t) / q);
  auto key = std::make_pair (t, q);
  auto found = quotients.find (key);
  if (found != quotients.end ())
    return found->second;

  gimple *def = SSA_NAME_DEF_STMT (t);
  tree res = make_ssa_name (type);
  quotients[key] = res;
  if (gphi *phi = dyn_cast <gphi *> (def))
    {
      gphi *nphi = create_phi_node (res, gimple_bb (phi));
      for (unsigned a = 0; a < gimple_phi_num_args (phi); ++a)
	add_phi_arg (nphi, divide (node, gimple_phi_arg_def (phi, a), q),
		     gimple_phi_arg_edge (phi, a), UNKNOWN_LOCATION);
      return res;
    }

  tree a = gimple_assign_rhs1 (def);
  tree b = gimple_num_ops (def) > 2 ? gimple_assign_rhs2 (def) : NULL_TREE;
  enum tree_code code = gimple_assign_rhs_code (def);
  gimple *stmt;
  switch (code)
    {
    case PLUS_EXPR:
    case MINUS_EXPR:
      stmt = gimple_build_assign (res, code, divide (node, a, q),
				  divide (node, b, q));
      break;
    case NEGATE_EXPR:
      stmt = gimple_build_assign (res, code, divide (node, a, q));
      break;
    case SSA_NAME:
    CASE_CONVERT:
      stmt = gimple_build_assign (res, NOP_EXPR, divide (node, a, q));
      break;
    case MULT_EXPR:
      {
	HOST_WIDE_INT c = tree_to_shwi (b);
	HOST_WIDE_INT g = gcd (absu_hwi (c), q);
	stmt = gimple_build_assign (res, MULT_EXPR, divide (node, a, q / g),
				    build_int_cst (type, c / g));
	break;
      }
    default:
      gcc_unreachable ();
    }
  gimple_stmt_iterator gsi = gsi_for_stmt (def);
  gsi_insert_after (&gsi, stmt, GSI_NEW_STMT);
  return res;
}

/* Every place where a tracked pointer is used, other than in pointer
   arithmetic.  Also checks that no statement was missed.  */

bool
remapper::collect_sites ()
{
  cgraph_node *node;
  FOR_EACH_DEFINED_FUNCTION (node)
    {
      if (!has_body_here (node))
	continue;
      basic_block bb;
      FOR_EACH_BB_FN (bb, DECL_STRUCT_FUNCTION (node->decl))
	{
	  for (gphi_iterator gsi = gsi_start_phis (bb); !gsi_end_p (gsi);
	       gsi_next (&gsi))
	    {
	      gphi *phi = gsi.phi ();
	      if (!tracked_p (gimple_phi_result (phi)))
		continue;
	      for (unsigned a = 0; a < gimple_phi_num_args (phi); ++a)
		if (!null_p (gimple_phi_arg_def (phi, a)))
		  sites.safe_push ({node, phi, SITE_PHI_ARG, a, 0});
	    }
	  for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);
	       gsi_next (&gsi))
	    {
	      gimple *stmt = gsi_stmt (gsi);
	      if (is_gimple_debug (stmt))
		continue;
	      if (gimple_assign_single_p (stmt))
		{
		  tree lhs = gimple_assign_lhs (stmt);
		  tree rhs = gimple_assign_rhs1 (stmt);
		  tree base = any_base (rhs);
		  if (base && tracked_p (base))
		    {
		      if (access_base (rhs, NULL) != base)
			return fail ("an access that is not understood", stmt);
		      sites.safe_push ({node, stmt, SITE_LOAD, 0,
					tree_to_shwi (TYPE_SIZE_UNIT
						      (TREE_TYPE (rhs)))});
		    }
		  base = any_base (lhs);
		  if (base && tracked_p (base))
		    {
		      if (access_base (lhs, NULL) != base)
			return fail ("an access that is not understood", stmt);
		      sites.safe_push ({node, stmt, SITE_STORE, 0,
					tree_to_shwi (TYPE_SIZE_UNIT
						      (TREE_TYPE (lhs)))});
		    }
		  /* The pointer goes into a variable.  */
		  if ((slot_of (lhs)
		       || (TREE_CODE (lhs) == MEM_REF
			   && slot_pointers.contains (TREE_OPERAND (lhs, 0))))
		      && tracked_p (rhs))
		    sites.safe_push ({node, stmt, SITE_OPERAND, 1, 0});
		  continue;
		}
	      /* Pointer arithmetic carries on; everything else that takes
		 the pointer takes it remapped.  */
	      if (is_gimple_assign (stmt)
		  && TREE_CODE_CLASS (gimple_assign_rhs_code (stmt))
		     != tcc_comparison)
		continue;
	      for (unsigned i = 0; i < gimple_num_ops (stmt); ++i)
		{
		  tree op = gimple_op (stmt, i);
		  if (!op || !tracked_p (op))
		    continue;
		  if (is_gimple_call (stmt) && op == gimple_call_lhs (stmt))
		    continue;
		  if (is_gimple_assign (stmt) && i == 0)
		    continue;
		  sites.safe_push ({node, stmt, SITE_OPERAND, i, 0});
		}
	    }
	}
    }
  return true;
}

bool
remapper::plan ()
{
  if (!collect_sites ())
    return false;

  /* The record: what all the terms of the addresses are multiples of, and
     all the constants by which a pointer itself is moved.  */
  HOST_WIDE_INT step = 0;
  for (const site &s : sites)
    {
      address addr;
      if (!site_address (s, &addr) || !addr.base)
	return fail ("an address that is not understood", s.stmt);
      if (null_p (addr.base))
	continue;
      if (!tracked_p (addr.base))
	return fail ("an address that is not understood", s.stmt);
      bool access = s.kind == SITE_LOAD || s.kind == SITE_STORE;
      for (auto &t : addr.terms)
	{
	  HOST_WIDE_INT m = multiple (s.node, t.first);
	  HOST_WIDE_INT c = absu_hwi (t.second);
	  if (m == 0)
	    continue;
	  if (c > (HOST_WIDE_INT_1 << 40) / m)
	    return fail ("an address that is not understood", s.stmt);
	  HOST_WIDE_INT before = step;
	  step = gcd (step, c * m);
	  if (dump_file && step != before)
	    {
	      fprintf (dump_file, "remap-arrays: step " HOST_WIDE_INT_PRINT_DEC
		       " from ", step);
	      print_gimple_stmt (dump_file, s.stmt, 0, TDF_SLIM);
	    }
	}
      if (!access && addr.cst)
	step = gcd (step, absu_hwi (addr.cst));
      if (access)
	element_bytes = MAX (element_bytes, s.size);
    }
  if (!step || !element_bytes)
    return fail ("the arrays are not walked");
  record_bytes = gcd (step, alloc_bytes);
  if (record_bytes % element_bytes != 0 || record_bytes / element_bytes < 2)
    return fail ("the arrays are not arrays of records");
  records = alloc_bytes / record_bytes;

  /* Every site has to fit that.  */
  for (const site &s : sites)
    {
      address addr;
      site_address (s, &addr);
      if (null_p (addr.base))
	continue;
      for (auto &t : addr.terms)
	{
	  HOST_WIDE_INT q
	    = record_bytes / gcd (absu_hwi (t.second), record_bytes);
	  hash_set<tree> visiting;
	  if (!can_divide (s.node, t.first, q, &visiting, 0))
	    return fail ("an address does not step by whole records in a way "
			 "that is understood", s.stmt);
	}
      if (s.kind != SITE_LOAD && s.kind != SITE_STORE)
	{
	  if (addr.cst % record_bytes != 0)
	    return fail ("a pointer is not at a whole record", s.stmt);
	  continue;
	}
      HOST_WIDE_INT in_record
	= ((addr.cst % record_bytes) + record_bytes) % record_bytes;
      if (in_record % element_bytes + s.size > element_bytes)
	return fail ("an access is not within one element", s.stmt);
    }
  return true;
}

/* The pointer, of type TYPE, that takes the place of the one at ADDR: for
   an access, to its element; otherwise the pointer itself, counted in
   elements.  Statements that compute it are added to SEQ.  */

tree
remapper::remapped (cgraph_node *node, const address &addr, bool, tree type,
		    gimple_seq *seq)
{
  HOST_WIDE_INT rb = record_bytes, eb = element_bytes;
  /* Floor division: the record that the constant is in, and where in
     it.  */
  HOST_WIDE_INT record = (addr.cst >= 0 ? addr.cst / rb
			  : -((-addr.cst + rb - 1) / rb));
  HOST_WIDE_INT in_record = addr.cst - record * rb;
  HOST_WIDE_INT cst = (eb * record + eb * (in_record / eb) * records
		       + in_record % eb);

  tree off = NULL_TREE;
  for (auto &t : addr.terms)
    {
      /* Terms can cancel.  */
      if (t.second == 0)
	continue;
      HOST_WIDE_INT g = gcd (absu_hwi (t.second), rb);
      tree v = divide (node, t.first, rb / g);
      v = gimple_convert (seq, sizetype, v);
      v = gimple_build (seq, MULT_EXPR, sizetype, v,
			build_int_cst (sizetype, (t.second / g) * eb));
      off = off ? gimple_build (seq, PLUS_EXPR, sizetype, off, v) : v;
    }
  if (cst || !off)
    {
      tree c = build_int_cst (sizetype, cst);
      off = off ? gimple_build (seq, PLUS_EXPR, sizetype, off, c) : c;
    }
  tree base = gimple_convert (seq, type, addr.base);
  if (integer_zerop (off))
    return base;
  return gimple_build (seq, POINTER_PLUS_EXPR, type, base, off);
}

void
remapper::rewrite ()
{
  /* What was promised about the pointers and does not hold for where
     they point now: an alignment greater than an element's.  */
  for (tree name : tracked)
    if (SSA_NAME_PTR_INFO (name))
      mark_ptr_info_alignment_unknown (SSA_NAME_PTR_INFO (name));

  /* The addresses first: rewriting changes what they are made of.  */
  auto_vec<address *> addrs;
  for (const site &s : sites)
    {
      address *addr = new address;
      site_address (s, addr);
      addrs.safe_push (addr);
    }

  for (unsigned i = 0; i < sites.length (); ++i)
    {
      const site &s = sites[i];
      address &addr = *addrs[i];
      if (null_p (addr.base))
	continue;
      push_cfun (DECL_STRUCT_FUNCTION (s.node->decl));
      bool access = s.kind == SITE_LOAD || s.kind == SITE_STORE;
      tree *op = site_operand (s);
      gimple_seq seq = NULL;
      tree ptr;
      if (access)
	{
	  tree ref = *op;
	  tree ptr_type = build_pointer_type (TREE_TYPE (ref));
	  ptr = remapped (s.node, addr, true, ptr_type, &seq);
	  tree nref = build2 (MEM_REF, TREE_TYPE (ref), ptr,
			      build_int_cst (reference_alias_ptr_type (ref),
					     0));
	  TREE_THIS_NOTRAP (nref) = TREE_THIS_NOTRAP (ref);
	  ptr = nref;
	}
      else
	ptr = remapped (s.node, addr, false, TREE_TYPE (*op), &seq);

      if (s.kind == SITE_PHI_ARG)
	{
	  gphi *phi = as_a <gphi *> (s.stmt);
	  if (seq)
	    {
	      edge e = gimple_phi_arg_edge (phi, s.op);
	      gimple_stmt_iterator gsi = gsi_last_bb (e->src);
	      if (!gsi_end_p (gsi) && stmt_ends_bb_p (gsi_stmt (gsi)))
		{
		  if (is_ctrl_stmt (gsi_stmt (gsi)))
		    gsi_insert_seq_before (&gsi, seq, GSI_SAME_STMT);
		  else
		    gsi_insert_seq_on_edge_immediate (e, seq);
		}
	      else
		gsi_insert_seq_after (&gsi, seq, GSI_NEW_STMT);
	    }
	  SET_PHI_ARG_DEF (phi, s.op, ptr);
	}
      else
	{
	  gimple_stmt_iterator gsi = gsi_for_stmt (s.stmt);
	  if (seq)
	    gsi_insert_seq_before (&gsi, seq, GSI_SAME_STMT);
	  *op = ptr;
	  update_stmt (s.stmt);
	}
      pop_cfun ();
    }
  for (address *a : addrs)
    delete a;
}

bool
remapper::run (cgraph_node *node, gcall *seed, bool only_marked)
{
  if (!add_seed (node, seed) || !close () || !plan ())
    return false;
  /* "#pragma loopopt noremap" on one of the allocations of the array keeps
     it as it is, and where some array of the program has "remap", only
     those that have it are taken.  */
  bool remap = false, noremap = false;
  for (gimple *s : seeds)
    if (gcall *call = dyn_cast <gcall *> (s))
      {
	remap |= gimple_call_loopopt_remap (call) == 1;
	noremap |= gimple_call_loopopt_remap (call) == 2;
      }
  if (noremap || (only_marked && !remap))
    {
      if (dump_file)
	fprintf (dump_file, "remap-arrays: left as it is by "
		 "\"#pragma loopopt\"\n");
      return false;
    }
  if (dump_file)
    fprintf (dump_file, "remap-arrays: %u allocation(s) of "
	     HOST_WIDE_INT_PRINT_DEC " bytes: " HOST_WIDE_INT_PRINT_DEC
	     " records of " HOST_WIDE_INT_PRINT_DEC " elements of "
	     HOST_WIDE_INT_PRINT_DEC " bytes; %u uses\n",
	     (unsigned) seeds.elements (), alloc_bytes, records,
	     record_bytes / element_bytes, element_bytes, sites.length ());
  rewrite ();
  return true;
}

unsigned int
ipa_remap_arrays ()
{
  cgraph_node *node;
  /* With what was decided for them applied: inlining above all.  */
  FOR_EACH_DEFINED_FUNCTION (node)
    if (has_body_here (node))
      node->get_body ();

  auto_vec<std::pair<cgraph_node *, gcall *> > candidates;
  FOR_EACH_DEFINED_FUNCTION (node)
    {
      if (!has_body_here (node))
	continue;
      basic_block bb;
      FOR_EACH_BB_FN (bb, DECL_STRUCT_FUNCTION (node->decl))
	for (gimple_stmt_iterator gsi = gsi_start_bb (bb); !gsi_end_p (gsi);
	     gsi_next (&gsi))
	  if (gimple_call_builtin_p (gsi_stmt (gsi), BUILT_IN_MALLOC))
	    candidates.safe_push (std::make_pair
				  (node, as_a <gcall *> (gsi_stmt (gsi))));
    }

  bool only_marked = false;
  for (auto &c : candidates)
    only_marked |= gimple_call_loopopt_remap (c.second) == 1;

  hash_set<gimple *> done;
  for (auto &c : candidates)
    {
      if (done.contains (c.second))
	continue;
      remapper r;
      r.run (c.first, c.second, only_marked);
      for (gimple *s : r.seeds)
	done.add (s);
      done.add (c.second);
    }
  return 0;
}

const pass_data pass_data_ipa_remap_arrays =
{
  SIMPLE_IPA_PASS, /* type */
  "remap-arrays", /* name */
  OPTGROUP_NONE, /* optinfo_flags */
  TV_IPA_REMAP_ARRAYS, /* tv_id */
  0, /* properties_required */
  0, /* properties_provided */
  0, /* properties_destroyed */
  0, /* todo_flags_start */
  0, /* todo_flags_finish */
};

class pass_ipa_remap_arrays : public simple_ipa_opt_pass
{
public:
  pass_ipa_remap_arrays (gcc::context *ctxt)
    : simple_ipa_opt_pass (pass_data_ipa_remap_arrays, ctxt)
  {}

  bool gate (function *) final override
  {
    return optimize && flag_remap_arrays && !seen_error ();
  }

  unsigned int execute (function *) final override
  {
    return ipa_remap_arrays ();
  }
}; // class pass_ipa_remap_arrays

} // anon namespace

simple_ipa_opt_pass *
make_pass_ipa_remap_arrays (gcc::context *ctxt)
{
  return new pass_ipa_remap_arrays (ctxt);
}

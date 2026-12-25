/* Modified for up-cpor on 2026-12-25. */


/*********************************************************************
 * (C) Copyright 2001 Albert Ludwigs University Freiburg
 *     Institute of Computer Science
 *
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 * 
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * 
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 59 Temple Place - Suite 330, Boston, MA  02111-1307, USA.
 * 
 *********************************************************************/


/*
 * THIS SOURCE CODE IS SUPPLIED  ``AS IS'' WITHOUT WARRANTY OF ANY KIND, 
 * AND ITS AUTHOR AND THE JOURNAL OF ARTIFICIAL INTELLIGENCE RESEARCH 
 * (JAIR) AND JAIR'S PUBLISHERS AND DISTRIBUTORS, DISCLAIM ANY AND ALL 
 * WARRANTIES, INCLUDING BUT NOT LIMITED TO ANY IMPLIED
 * WARRANTIES OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE, AND
 * ANY WARRANTIES OR NON INFRINGEMENT.  THE USER ASSUMES ALL LIABILITY AND
 * RESPONSIBILITY FOR USE OF THIS SOURCE CODE, AND NEITHER THE AUTHOR NOR
 * JAIR, NOR JAIR'S PUBLISHERS AND DISTRIBUTORS, WILL BE LIABLE FOR 
 * DAMAGES OF ANY KIND RESULTING FROM ITS USE.  Without limiting the 
 * generality of the foregoing, neither the author, nor JAIR, nor JAIR's
 * publishers and distributors, warrant that the Source Code will be 
 * error-free, will operate without interruption, or will meet the needs 
 * of the user.
 */











/*********************************************************************
 *
 * File: search.c
 *
 * Description: implementation of routines that search the state space
 *
 *              ADL version, Enforced Hill-climbing enhanced with
 *                           informed Goal Added Deletion Heuristic,
 *
 *                           and, alternatively, standard Best First Search
 *
 *
 * Author: Joerg Hoffmann 2000
 *
 *********************************************************************/ 









#include <string.h>

#include "ff.h"

#include "memory.h"

#include "relax.h"
#include "search.h"














/*****************
 * LOCAL GLOBALS *
 *****************/









/* search space for EHC
 */
EhcNode *lehc_space_head, *lehc_space_end, *lehc_current_start, *lehc_current_end;



/* states that are already members of the breadth - first search space in EHC
 */
StateTable lehc_states;



/* states that are already encountered by current serial plan
 */
StateTable lencountered_states;



/* the states that the current serial plan goes through, by step
 */
StoredState **lplan_states;



/* the open nodes of the search space by h value, up to lbfs_num_queues; none
 * has a value below lbfs_min_h
 */
BfsQueue *lbfs_open;
int lbfs_num_queues;
int lbfs_min_h;



/* the nodes that are not open any more
 */
BfsNode *lbfs_space_had;



/* states that are already members of the best first search space, or that
 * cannot reach the goal
 */
StateTable lbfs_states;












/********************************
 * EHC FUNCTION, CALLED BY MAIN *
 ********************************/











Bool do_enforced_hill_climbing( void )

{

  static State S, S_;
  int h, h_;

  /* initialize plan and search space
   */
  make_space_in_plan( 0 );
  store_state( &lencountered_states, &ginitial_state, &(lplan_states[0]) );
  lplan_states[0]->step = 0;

  lehc_space_head = new_EhcNode();
  lehc_space_end = lehc_space_head;

  make_state( &S, gnum_ft_conn ); 
  make_state( &S_, gnum_ft_conn );
  
  /* start enforced Hill-climbing
   */

  source_to_dest( &S, &ginitial_state );
  h = get_1P_and_H( &S );

  if ( h == INFINITY ) {
    return FALSE;
  }

  while ( h != 0 ) {
    if ( !search_for_better_state( &S, h, &S_, &h_ ) ) {
      return FALSE;
    }
    source_to_dest( &S, &S_ );
    h = h_;
  }

  return TRUE;

}











/*************************************************
 * FUNCTIONS FOR BREADTH FIRST SEARCH IN H SPACE *
 *************************************************/













Bool search_for_better_state( State *S, int h, State *S_, int *h_ )

{

  static Bool first_call = TRUE;
  static State S__;

  int i, h__, g;
  StoredState *stored;

  if ( first_call ) {
    make_state( &S__, gnum_ft_conn );
    first_call = FALSE;
  }

  store_state( &lehc_states, S, &stored );

  lehc_current_end = lehc_space_head->next;
  for ( i = 0; i < gnum_H; i++ ) {
    g = result_to_dest( &S__, S, gH[i] );
    add_to_ehc_space( &S__, gH[i], NULL, g );
  }
  lehc_current_start = lehc_space_head->next;

  while ( TRUE ) {  
    if ( lehc_current_start == lehc_current_end ) {
      clear_table( &lehc_states );
      return FALSE;
    }
    h__ = expand_first_node( h );
    if ( LESS( h__, h ) ) {
      break;
    }
  }

  load_state( S_, lehc_current_start->S );
  *h_ = h__;

  extract_plan_fragment();

  clear_table( &lehc_states );

  return TRUE;

}



void add_to_ehc_space( State *S, int op, EhcNode *father, int new_goal )

{

  StoredState *stored;

  /* see if state is already a part of this search space
   */
  if ( !store_state( &lehc_states, S, &stored ) ) {
    return;
  }

  if ( !lehc_current_end ) {
    lehc_current_end = new_EhcNode();
    lehc_space_end->next = lehc_current_end;
    lehc_space_end = lehc_current_end;
  }

  lehc_current_end->S = stored;
  lehc_current_end->op = op;
  lehc_current_end->father = father;
  lehc_current_end->new_goal = new_goal;

  lehc_current_end = lehc_current_end->next;

}



int expand_first_node( int h )

{

  static Bool fc = TRUE;
  static State S, S_;

  int h_, i, g;

  if ( fc ) {
    make_state( &S, gnum_ft_conn );
    make_state( &S_, gnum_ft_conn );
    fc = FALSE;
  }

  load_state( &S, lehc_current_start->S );
  h_ = get_1P_and_H( &S );
    
  if ( h_ == INFINITY ) {
    lehc_current_start = lehc_current_start->next;
    return h_;
  }

  if ( lehc_current_start->new_goal != -1 &&
       new_goal_gets_deleted( lehc_current_start ) ) {
    lehc_current_start = lehc_current_start->next;
    return INFINITY;
  }

  if ( h_ < h ) {
    return h_;
  }

  for ( i = 0; i < gnum_H; i++ ) {
    g = result_to_dest( &S_, &S, gH[i] );
    add_to_ehc_space( &S_, gH[i], lehc_current_start, g );
  }
    
  lehc_current_start = lehc_current_start->next;

  return h_;

}











/*****************************************************
 * HASH TABLES FOR RECOGNIZING REPEATED STATES       *
 *****************************************************/












/* finds the entry of the state S, and says whether it had to be made; its step
 * is -1 then
 */
Bool store_state( StateTable *t, State *S, StoredState **stored )

{

  static uint64_t *bits = NULL;

  int i, num_words = gnum_ft_conn / 64 + 1;
  uint64_t hash = 0;
  StoredState *s;

  if ( !bits ) {
    bits = ( uint64_t * ) checked_calloc( num_words, sizeof( uint64_t ) );
  }

  memset( bits, 0, num_words * sizeof( uint64_t ) );
  for ( i = 0; i < S->num_F; i++ ) {
    bits[S->F[i] / 64] |= ( uint64_t ) 1 << ( S->F[i] % 64 );
  }
  for ( i = 0; i < num_words; i++ ) {
    hash = ( hash ^ bits[i] ) * 0x9E3779B97F4A7C15u;
    hash ^= hash >> 32;
  }

  if ( t->num_states == t->num_buckets ) {
    enlarge_table( t );
  }
  for ( s = t->buckets[hash % t->num_buckets]; s; s = s->next ) {
    if ( s->hash == hash &&
	 memcmp( s->bits, bits, num_words * sizeof( uint64_t ) ) == 0 ) {
      *stored = s;
      return FALSE;
    }
  }

  s = ( StoredState * ) 
    checked_calloc( 1, sizeof( StoredState ) + num_words * sizeof( uint64_t ) );
  s->hash = hash;
  s->step = -1;
  memcpy( s->bits, bits, num_words * sizeof( uint64_t ) );
  s->next = t->buckets[hash % t->num_buckets];
  t->buckets[hash % t->num_buckets] = s;
  t->num_states++;

  *stored = s;
  return TRUE;

}



void enlarge_table( StateTable *t )

{

  size_t i, num_buckets = t->num_buckets ? 2 * t->num_buckets : 256;
  StoredState **buckets, *s, *next;

  buckets = ( StoredState ** ) 
    checked_calloc( num_buckets, sizeof( StoredState * ) );
  for ( i = 0; i < t->num_buckets; i++ ) {
    for ( s = t->buckets[i]; s; s = next ) {
      next = s->next;
      s->next = buckets[s->hash % num_buckets];
      buckets[s->hash % num_buckets] = s;
    }
  }

  free( t->buckets );
  t->buckets = buckets;
  t->num_buckets = num_buckets;

}



void clear_table( StateTable *t )

{

  size_t i;
  StoredState *s, *next;

  for ( i = 0; i < t->num_buckets; i++ ) {
    for ( s = t->buckets[i]; s; s = next ) {
      next = s->next;
      free( s );
    }
  }

  free( t->buckets );
  t->buckets = NULL;
  t->num_buckets = 0;
  t->num_states = 0;

}



void load_state( State *dest, StoredState *source )

{

  int i;
  uint64_t bits;

  dest->num_F = 0;
  for ( i = 0; i < gnum_ft_conn; i += 64 ) {
    for ( bits = source->bits[i / 64]; bits; bits &= bits - 1 ) {
      dest->F[dest->num_F++] = i + __builtin_ctzll( bits );
    }
  }

}












/***************************************************
 * FUNCTIONS FOR UPDATING THE CURRENT SERIAL PLAN, *
 * BASED ON SEARCH SPACE INFORMATION .             *
 *                                                 *
 * EMPLOY SOMEWHAT TEDIOUS HASHING PROCEDURE TO    *
 * AVOID REPEATED STATES IN THE PLAN               *
 ***************************************************/












void extract_plan_fragment( void )

{

  static State S;

  EhcNode *i;
  int j, num_ops = 0;

  if ( !S.F ) {
    make_state( &S, gnum_ft_conn );
  }

  /* the new part of the plan starts in the last state that the plan already
   * goes through; what the plan did after that state is dropped
   */
  for ( i = lehc_current_start; i; i = i->father ) {
    load_state( &S, i->S );
    store_state( &lencountered_states, &S, &(i->S) );
    if ( i->S->step != -1 ) {
      for ( j = i->S->step + 1; j <= gnum_plan_ops; j++ ) {
	lplan_states[j]->step = -1;
      }
      gnum_plan_ops = i->S->step;
      break;
    }
    num_ops++;
  }

  gnum_plan_ops += num_ops;
  make_space_in_plan( gnum_plan_ops );
  i = lehc_current_start;
  for ( j = gnum_plan_ops; j > gnum_plan_ops - num_ops; j-- ) {
    gplan_ops[j-1] = i->op;
    lplan_states[j] = i->S;
    i->S->step = j;
    i = i->father;
  }

}



/* makes gplan_ops and lplan_states large enough for a plan of this length
 */
void make_space_in_plan( int num_ops )

{

  static int max_ops = 0;

  if ( num_ops < max_ops ) {
    return;
  }

  max_ops = 2 * num_ops + 1;
  gplan_ops = ( int * ) checked_realloc( gplan_ops, max_ops, sizeof( int ) );
  lplan_states = ( StoredState ** )
    checked_realloc( lplan_states, max_ops, sizeof( StoredState * ) );

}












/*********************************
 * ADDED GOAL DELETION HEURISTIC *
 *********************************/













Bool new_goal_gets_deleted( EhcNode *n )

{

  int i, j, ef, new_goal = n->new_goal;

  for ( i = 0; i < gnum_in_plan_E; i++ ) {
    ef = gin_plan_E[i];
    for ( j = 0; j < gef_conn[ef].num_D; j++ ) {
      if ( gef_conn[ef].D[j] == new_goal ) {
	return TRUE;
      }
    }
  }

  return FALSE;

}















/************************************
 * BEST FIRST SEARCH IMPLEMENTATION *
 ************************************/














Bool do_best_first_search( void )

{

  static State S, S_;

  BfsNode *first;
  int i;

  make_state( &S, gnum_ft_conn );
  make_state( &S_, gnum_ft_conn );

  add_to_bfs_space( &ginitial_state, -1, NULL );

  while ( TRUE ) {
    if ( (first = take_first_bfs_node()) == NULL ) {
      return FALSE;
    }

    if ( first->h == 0 ) {
      break;
    }

    load_state( &S, first->S );
    get_A( &S );
    for ( i = 0; i < gnum_A; i++ ) {
      result_to_dest( &S_, &S, gA[i] );
      add_to_bfs_space( &S_, gA[i], first );
    }
  }

  extract_plan( first );
  return TRUE;

}



void add_to_bfs_space( State *S, int op, BfsNode *father )

{

  BfsNode *new;
  BfsQueue *q;
  StoredState *stored;
  int h;

  /* see if state is already a part of this search space
   */
  if ( !store_state( &lbfs_states, S, &stored ) ) {
    return;
  }

  h = get_1P( S );

  if ( h == INFINITY ) {
    return;
  }

  new = new_BfsNode();
  new->S = stored;
  new->op = op;
  new->h = h;
  new->father = father;

  if ( h >= lbfs_num_queues ) {
    lbfs_open = ( BfsQueue * ) 
      checked_realloc( lbfs_open, 2 * ( size_t ) h + 1, sizeof( BfsQueue ) );
    while ( lbfs_num_queues < 2 * h + 1 ) {
      lbfs_open[lbfs_num_queues++].first = NULL;
    }
  }
  q = &(lbfs_open[h]);
  if ( q->first ) {
    q->last->next = new;
  } else {
    q->first = new;
  }
  q->last = new;
  if ( h < lbfs_min_h ) {
    lbfs_min_h = h;
  }

}



/* closes and returns the node that was found first among those with the lowest
 * h value; NULL if there is no open node
 */
BfsNode *take_first_bfs_node( void )

{

  BfsNode *first;

  while ( lbfs_min_h < lbfs_num_queues && !lbfs_open[lbfs_min_h].first ) {
    lbfs_min_h++;
  }
  if ( lbfs_min_h == lbfs_num_queues ) {
    return NULL;
  }

  first = lbfs_open[lbfs_min_h].first;
  lbfs_open[lbfs_min_h].first = first->next;

  first->next = lbfs_space_had;
  lbfs_space_had = first;

  return first;

}



void extract_plan( BfsNode *last )

{

  BfsNode *i;
  int j;

  gnum_plan_ops = 0;
  for ( i = last; i->father; i = i->father ) {
    gnum_plan_ops++;
  }

  make_space_in_plan( gnum_plan_ops );
  j = gnum_plan_ops;
  for ( i = last; i->father; i = i->father ) {
    gplan_ops[--j] = i->op;
  }

}












/****************************
 * STATE HANDLING FUNCTIONS *
 ****************************/












/* function that computes state transition as induced by a
 * normalized ADL action. Adds go before deletes!
 *
 * a bit odd in implementation:
 * function returns number of new goal that came in when applying
 * op to source; needed for Goal Added Deletion Heuristic
 */
int result_to_dest( State *dest, State *source, int op )

{

  static Bool first_call = TRUE;
  static Bool *in_source, *in_dest, *in_del, *true_ef;
  static int *del, num_del;

  int i, j, ef;
  int r = -1;
  
  if ( first_call ) {
    in_source = ( Bool * ) checked_calloc( gnum_ft_conn, sizeof( Bool ) );
    in_dest = ( Bool * ) checked_calloc( gnum_ft_conn, sizeof( Bool ) );
    in_del = ( Bool * ) checked_calloc( gnum_ft_conn, sizeof( Bool ) );
    true_ef = ( Bool * ) checked_calloc( gnum_ef_conn, sizeof( Bool ) );
    del = ( int * ) checked_calloc( gnum_ft_conn, sizeof( int ) );
    for ( i = 0; i < gnum_ft_conn; i++ ) {
      in_source[i] = FALSE;
      in_dest[i] = FALSE;
      in_del[i] = FALSE;
    }
    for ( i = 0; i < gnum_ef_conn; i++ ) {
      true_ef[i] = FALSE;
    }
    first_call = FALSE;
  }

  /* setup true facts for effect cond evaluation
   */
  for ( i = 0; i < source->num_F; i++ ) {
    in_source[source->F[i]] = TRUE;
  }

  /* setup deleted facts
   */
  num_del = 0;
  for ( i = 0; i < gop_conn[op].num_E; i++ ) {
    ef = gop_conn[op].E[i];
    for ( j = 0; j < gef_conn[ef].num_PC; j++ ) {
      if ( !in_source[gef_conn[ef].PC[j]] ) break;
    }
    if ( j < gef_conn[ef].num_PC ) continue;
    true_ef[i] = TRUE;
    for ( j = 0; j < gef_conn[ef].num_D; j++ ) {
      if ( in_del[gef_conn[ef].D[j]] ) continue;
      in_del[gef_conn[ef].D[j]] = TRUE;
      del[num_del++] = gef_conn[ef].D[j];
    }
  }

  /* put all non-deleted facts from source into dest.
   * need not check for put-in facts here,
   * as initial state is made doubles-free, and invariant keeps
   * true through the transition procedure
   */
  dest->num_F = 0;
  for ( i = 0; i < source->num_F; i++ ) {
    if ( in_del[source->F[i]] ) {
      continue;
    }
    dest->F[dest->num_F++] = source->F[i];
    in_dest[source->F[i]] = TRUE;
  }

  /* now, finally, add all fullfilled effect adds to dest; 
   * each fact at most once!
   */
  for ( i = 0; i < gop_conn[op].num_E; i++ ) {
    if ( !true_ef[i] ) continue;
    ef = gop_conn[op].E[i];
    for ( j = 0; j < gef_conn[ef].num_A; j++ ) {
      if ( in_dest[gef_conn[ef].A[j]] ) {
	continue;
      }
      dest->F[dest->num_F++] = gef_conn[ef].A[j];
      in_dest[gef_conn[ef].A[j]] = TRUE;
      if ( gft_conn[gef_conn[ef].A[j]].is_global_goal ) {
	r = gef_conn[ef].A[j];
      }
    }
  }

  /* unset infos
   */
  for ( i = 0; i < source->num_F; i++ ) {
    in_source[source->F[i]] = FALSE;
  }
  for ( i = 0; i < dest->num_F; i++ ) {
    in_dest[dest->F[i]] = FALSE;
  }
  for ( i = 0; i < num_del; i++ ) {
    in_del[del[i]] = FALSE;
  }
  for ( i = 0; i < gop_conn[op].num_E; i++ ) {
    true_ef[i] = FALSE;
  }

  return r;

}



void source_to_dest( State *dest, State *source )

{

  int i;

  for ( i = 0; i < source->num_F; i++ ) {
    dest->F[i] = source->F[i];
  }
  dest->num_F = source->num_F;

}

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
 * File: inst_final.c
 * Description: the connectivity graph of the actions
 *
 *
 * Author: Joerg Hoffmann 2000
 *
 *********************************************************************/ 









#include "ff.h"

#include "memory.h"

#include "inst_final.h"









/* an effect that changes nothing is left out. every other one stays, also in an
 * action that only deletes: a fact that is gone can keep a conditional delete
 * from happening
 */
void build_connectivity_graph( void )

{

  int i, j, n_op, num_effects = 0;
  Bool *marked;
  Action *a;
  ActionEffect *e;
  EfConn *ef;
  FtConn *ft;

  gnum_ft_conn = gnum_relevant_facts;
  gnum_op_conn = gnum_actions;
  gft_conn = ( FtConn * ) checked_calloc( gnum_ft_conn, sizeof( FtConn ) );
  gop_conn = ( OpConn * ) checked_calloc( gnum_op_conn, sizeof( OpConn ) );
  for ( i = 0; i < gnum_actions; i++ ) {
    num_effects += gactions[i].num_effects;
  }
  gef_conn = ( EfConn * ) checked_calloc( num_effects, sizeof( EfConn ) );
  gnum_ef_conn = 0;

  marked = ( Bool * ) checked_calloc( gnum_ft_conn, sizeof( Bool ) );

  for ( n_op = 0; n_op < gnum_op_conn; n_op++ ) {
    a = &(gactions[n_op]);
    gop_conn[n_op].E = ( int * ) checked_calloc( a->num_effects, sizeof( int ) );

    for ( i = 0; i < a->num_effects; i++ ) {
      e = &(a->effects[i]);
      ef = &(gef_conn[gnum_ef_conn]);

      ef->A = e->adds;
      ef->num_A = e->num_adds;

      /* the deletes, without those that the effect adds again
       */
      for ( j = 0; j < e->num_adds; j++ ) {
	marked[e->adds[j]] = TRUE;
      }
      ef->D = ( int * ) checked_calloc( e->num_dels, sizeof( int ) );
      ef->num_D = 0;
      for ( j = 0; j < e->num_dels; j++ ) {
	if ( !marked[e->dels[j]] ) {
	  ef->D[ef->num_D++] = e->dels[j];
	}
      }
      for ( j = 0; j < e->num_adds; j++ ) {
	marked[e->adds[j]] = FALSE;
      }

      if ( ef->num_A == 0 && ef->num_D == 0 ) {
	free( ef->D );
	continue;
      }

      /* the preconditions and the conditions, each fact once
       */
      ef->PC = ( int * )
	checked_calloc( ( size_t ) a->num_preconds + e->num_conditions, sizeof( int ) );
      for ( j = 0; j < a->num_preconds; j++ ) {
	ef->PC[ef->num_PC++] = a->preconds[j];
	marked[a->preconds[j]] = TRUE;
      }
      for ( j = 0; j < e->num_conditions; j++ ) {
	if ( !marked[e->conditions[j]] ) {
	  ef->PC[ef->num_PC++] = e->conditions[j];
	}
      }
      for ( j = 0; j < a->num_preconds; j++ ) {
	marked[a->preconds[j]] = FALSE;
      }

      ef->op = n_op;
      gop_conn[n_op].E[gop_conn[n_op].num_E++] = gnum_ef_conn++;
    }
  }

  free( marked );

  /* the same relations from the side of the facts; the first sweep only counts
   * the space we need
   */
  for ( ef = gef_conn; ef < gef_conn + gnum_ef_conn; ef++ ) {
    for ( j = 0; j < ef->num_PC; j++ ) {
      gft_conn[ef->PC[j]].num_PC++;
    }
    for ( j = 0; j < ef->num_A; j++ ) {
      gft_conn[ef->A[j]].num_A++;
    }
  }

  for ( i = 0; i < gnum_ft_conn; i++ ) {
    ft = &(gft_conn[i]);
    ft->PC = ( int * ) checked_calloc( ft->num_PC, sizeof( int ) );
    ft->num_PC = 0;
    ft->A = ( int * ) checked_calloc( ft->num_A, sizeof( int ) );
    ft->num_A = 0;

    ft->rand = random() % BIG_INT;
  }

  for ( i = 0; i < gnum_ef_conn; i++ ) {
    ef = &(gef_conn[i]);
    for ( j = 0; j < ef->num_PC; j++ ) {
      ft = &(gft_conn[ef->PC[j]]);
      ft->PC[ft->num_PC++] = i;
    }
    for ( j = 0; j < ef->num_A; j++ ) {
      ft = &(gft_conn[ef->A[j]]);
      ft->A[ft->num_A++] = i;
    }
  }

  for ( i = 0; i < ggoal_state.num_F; i++ ) {
    gft_conn[ggoal_state.F[i]].is_global_goal = TRUE;
  }

}

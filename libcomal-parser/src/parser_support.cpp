/*
 * OpenComal -- a free Comal implementation
 *
 * This file is part of the OpenComal package.
 * (c) Copyright 1992-2002 Jos Visser <josv@osp.nl>
 *
 * The OpenComal package is covered by the GNU General Public
 * License. See doc/LICENSE for more information.
 */

/* Parser Support Routines */

#include "comal_base.h"
#include "parser.tab.h"
#include "comal_misc.h"
#include "lexer_support.h"
#include "comal_string_utils.h"
#include "parser_support.h"
#include "comal_id.h"

#include <stdarg.h>

PRIVATE int pars_error_happened = 0;
PRIVATE char pars_errtxt[MAX_LINELEN];

#define ISARRAY(e) ( e && (e->optype==T_ARRAY || e->optype==T_SARRAY) )
#define ISARRAY2(f) ( f && ISARRAY(f->e.exp) )

#define PARS_ALLOC(type) static_cast<type *>(mem_alloc(PARSE_POOL, sizeof(type)))
#define PARS_REVERSE(type, root) static_cast<type *>(my_reverse(root))

PUBLIC void yyerror(const char *s)
{
	/* No action here */
}


PUBLIC struct exp_list *pars_explist_item(struct expression *exp,
					  struct exp_list *next)
{
	struct exp_list *work =
	    PARS_ALLOC(struct exp_list);

	work->exp = exp;
	work->next = next;

	return work;
}


PUBLIC struct print_list *pars_printlist_item(int pr_sep,
					      struct expression *exp,
					      struct print_list *next)
{
	struct print_list *work =
	    PARS_ALLOC(struct print_list);

	work->pr_sep = pr_sep;
	work->exp = exp;
	work->next = next;

	return work;
}


PUBLIC struct dim_list *pars_dimlist_item(struct id_rec *id,
					  struct expression *strlen,
					  struct dim_ension *root)
{
	struct dim_list *work =
	    PARS_ALLOC(struct dim_list);

	work->id = id;
	work->strlen = strlen;
	work->dimensionroot = PARS_REVERSE(struct dim_ension, root);

	return work;
}


PUBLIC struct when_list *pars_whenlist_item(int op, struct expression *exp,
					    struct when_list *next)
{
	struct when_list *work =
	    PARS_ALLOC(struct when_list);

	work->op = op;
	work->exp = exp;
	work->next = next;

	return work;
}


PUBLIC struct assign_list *pars_assign_item(int op,
					    struct expression *lval,
					    struct expression *rval)
{
	struct assign_list *work =
	    PARS_ALLOC(struct assign_list);

	if (op!=becomesSYM && (ISARRAY(lval) || ISARRAY2(rval)))
		pars_error("Semi-complex assignment (e.g. :+ and :-) not supported with arrays");

	work->op = op;
	work->lval = lval;
	work->exp = rval;
	work->next = NULL;

	return work;
}


#define GETEXP(x) struct expression *work = static_cast<struct expression *>(mem_alloc(PARSE_POOL, sizeof(int) + sizeof(enum optype) + (x)))

PUBLIC struct expression *pars_exp_const(int op)
{
	GETEXP(0);

	work->optype = T_CONST;
	work->op = op;

	return work;
}

PUBLIC struct expression *pars_exp_unary(int op, struct expression *exp)
{
	GETEXP(sizeof(struct expression *));

	work->optype = T_UNARY;

	work->op = op;
	work->e.exp = exp;

	if (exp && ISARRAY(exp))
		pars_error("Arrays may not be part of an expression");

	return work;
}


PUBLIC struct expression *pars_exp_sys(int sym, enum optype type,
				       struct exp_list *exproot)
{
	GETEXP(sizeof(struct exp_list *));

	work->optype = type;
	work->op = sym;

	 work->e.exproot = exproot;

	return work;
}


PUBLIC struct expression *pars_exp_binary(int op, struct expression *exp1,
					  struct expression *exp2)
{
	GETEXP(sizeof(struct two_exp));

	work->optype = T_BINARY;
	work->op = op;
	work->e.twoexp.exp1 = exp1;
	work->e.twoexp.exp2 = exp2;

	if (ISARRAY(exp1) || ISARRAY(exp2))
		pars_error("Arrays may not be part of an expression");

	return work;
}

PUBLIC struct expression *pars_exp_int(long num)
{
	GETEXP(sizeof(long));

	work->optype = T_INTNUM;
	work->e.num = num;

	return work;
}

PUBLIC struct expression *pars_exp_float(struct dubbel *d)
{
	GETEXP(sizeof(struct dubbel));

	work->optype = T_FLOAT;
	work->e.fnum.val = d->val;
	work->e.fnum.text = my_strdup(PARSE_POOL,d->text);

	return work;
}

PUBLIC struct expression *pars_exp_string(struct string *str)
{
	GETEXP(sizeof(struct string *));

	work->optype = T_STRING;
	work->e.str = str;

	return work;
}

PUBLIC struct expression *pars_exp_string_from_name(const char *name)
{
	return pars_exp_string(str_make(PARSE_POOL, (char *)name));
}

PUBLIC struct expression *pars_exp_id(int op, struct id_rec *id,
				      struct exp_list *exproot)
{
	GETEXP(sizeof(struct exp_id));

	work->optype = T_ID;
	work->op = op;
	work->e.expid.id = id;
	work->e.expid.exproot = PARS_REVERSE(struct exp_list, exproot);

	return work;
}

PUBLIC struct expression *pars_exp_array(int op, struct id_rec *id, enum optype type)
{
	GETEXP(sizeof(struct exp_id));

	work->optype = type;
	work->op = op;
	work->e.expid.id = id;

	return work;
}


PUBLIC struct expression *pars_exp_sid(struct id_rec *id,
				       struct exp_list *exproot,
				       struct two_exp *twoexp)
{
	GETEXP(sizeof(struct exp_sid));

	work->optype = T_SID;
	work->op = stringidSYM;
	work->e.expsid.id = id;
	work->e.expsid.exproot = PARS_REVERSE(struct exp_list, exproot);

	if (!twoexp)
		work->e.expsid.twoexp = NULL;
	else {
		work->e.expsid.twoexp = PARS_ALLOC(struct two_exp);
		*work->e.expsid.twoexp = *twoexp;
	}

	return work;
}


PUBLIC struct expression *pars_exp_substr(struct expression *exp,
					  struct two_exp *twoexp)
{
	GETEXP(sizeof(struct exp_substr));

	if (ISARRAY(exp))
		pars_error("You may not take a substring of an array in this way");


	work->optype = T_SUBSTR;
	work->e.expsubstr.exp = exp;
	work->e.expsubstr.twoexp = *twoexp;

	return work;
}


PUBLIC struct expression *pars_exp_num(struct expression *numexp)
{
	GETEXP(sizeof(struct expression *));

	work->optype = T_EXP_IS_NUM;
	work->e.exp = numexp;

	return work;
}


PUBLIC struct expression *pars_exp_str(struct expression *strexp)
{
	GETEXP(sizeof(struct expression *));

	work->optype = T_EXP_IS_STRING;
	work->e.exp = strexp;

	return work;
}


PUBLIC void pars_error(const char *s, ...)
{
	va_list ap;

	if (pars_error_happened)
		return;

	va_start(ap, s);

	pars_error_happened = lex_pos();
	vsprintf(pars_errtxt, s, ap);
	va_end(ap);
}


PUBLIC int pars_handle_error()
{
	int i = pars_error_happened;

	if (i) {
		my_printf(MSG_ERROR, 1, pars_errtxt);
		id_reset();
		mem_freepool(PARSE_POOL);
		pars_error_happened = 0;
	}

	return i;
}

PUBLIC int pars_handle_error_silent()
{
	int i = pars_error_happened;

	if (i) {
		id_reset();
		mem_freepool(PARSE_POOL);
		pars_error_happened = 0;
	}

	return i;
}

PUBLIC void pars_clear_error()
{
	pars_error_happened = 0;
	pars_errtxt[0] = '\0';
}

PUBLIC const char *pars_last_error()
{
	return pars_errtxt;
}

PUBLIC int pars_last_error_pos()
{
	return pars_error_happened;
}

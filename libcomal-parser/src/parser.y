%{
#define YYDEBUG 1

/*
 * OpenComal -- a free Comal implementation
 *
 * This file is part of the OpenComal package.
 * (c) Copyright 1992-2002 Jos Visser <josv@osp.nl>
 *
 * The OpenComal package is covered by the GNU General Public
 * License. See doc/LICENSE for more information.
 */


/* The OpenComal parser */

#define PDCPARS

#include "comal_base.h"
#include "parser_support.h"
#include "comal_misc.h"
#include "comal_id.h"
#include "comal_program.h"
#include "comal_ast_modern.h"
#include "modern_builders.h"
#include "ast_compat.h"

#include <string.h>

#define yyunion(x,y)	( (*(x)) = (*(y)) )

PUBLIC struct comal_line c_line;
PUBLIC comal::ComalLine* c_line_modern = nullptr;

PRIVATE void p_error(const char *msg);

extern int yylex();
extern int exp_list_of_nums(struct exp_list *root);
extern const char *exp_cmd(struct expression *exp);
extern struct comal_line *stat_dup(struct comal_line *stat);

#define PARS_ALLOC(type) static_cast<type *>(mem_alloc(PARSE_POOL, sizeof(type)))
#define PARS_REVERSE(type, root) static_cast<type *>(my_reverse(root))

%}

/* A string variable followed by '(' can start an array index or a substring
   (a$(1) or a$(1:2)). Bison shifts, which reads it as an index first. */
%expect 3

%union
	{
		long num;
		int inum;
		struct string *str;
		struct id_rec *id;
		struct dubbel dubbel;
		struct expression *exp;
		struct { struct id_rec *id; int array; } oneparm;
		struct two_num twonum;
		struct two_exp twoexp;
		struct two_exp *twoexpp;
		struct comal_line cl;
		struct comal_line *pcl;
		void *pcl_modern;  /* actually comal::ComalLine* */
		struct exp_list *expptr;
		struct ext_rec *extptr;
		struct dim_list *dimptr;
		struct dim_ension *dimensionptr;
		struct parm_list *parmptr;
		struct print_list *printptr;
		struct import_list *importptr;
		struct input_modifier *imod;
		struct when_list *whenptr;
		struct assign_list *assignptr;
		struct open_rec openrec;
	}

%token	andSYM 
%token	andthenSYM
%token	appendSYM 
%token	becomesSYM 
%token	becplusSYM
%token	becminusSYM
%token	caseSYM 
%token	chdirSYM
%token	closedSYM 
%token	closeSYM 
%token	colonSYM
%token	commaSYM 
%token	cursorSYM
%token	dataSYM 
%token	delSYM 
%token	dimSYM
%token  dirSYM
%token  drawSYM
%token  playSYM
%token  toneSYM
%token  sleepSYM
%token	divideSYM 
%token	divSYM 
%token	doSYM 
%token	downtoSYM 
%token	dynamicSYM
%token	elifSYM 
%token	elseSYM
%token	endcaseSYM 
%token	endforSYM 
%token	endfuncSYM 
%token	endifSYM 
%token	endloopSYM
%token	endprocSYM 
%token	endSYM 
%token	endtrapSYM 
%token	endwhileSYM 
%token	eolnSYM 
%token	eorSYM 
%token	eqlSYM 
%token	escSYM
%token	execSYM 
%token	exitSYM
%token	externalSYM
%token	fileSYM
%token	queueSYM
%token	forSYM 
%token	funcSYM 
%token	geqSYM 
%token	gtrSYM 
%token	handlerSYM
%token	ifSYM 
%token	importSYM 
%token	inputSYM 
%token	inSYM
%token	leqSYM 
%token	localSYM
%token	loopSYM 
%token	lparenSYM 
%token	lssSYM 
%token	minusSYM 
%token	mkdirSYM
%token	modSYM 
%token	nameSYM
%token	neqSYM 
%token	nullSYM 
%token	ofSYM 
%token	openSYM 
%token	orSYM 
%token	orthenSYM
%token	osSYM 
%token	otherwiseSYM 
%token	pageSYM
%token	plusSYM 
%token	powerSYM
%token	printSYM 
%token	procSYM 
%token	randomSYM 
%token	readSYM 
%token	read_onlySYM 
%token	refSYM
%token	repeatSYM 
%token	restoreSYM 
%token  retrySYM
%token	returnSYM 
%token	rmdirSYM
%token	rndSYM
%token	rparenSYM 
%token	select_inputSYM 
%token	select_outputSYM 
%token	semicolonSYM
%token	staticSYM
%token	stepSYM 
%token	stopSYM 
%token	spawnSYM
%token	waitSYM
%token	sysSYM 
%token	syssSYM
%token	thenSYM 
%token	timesSYM 
%token	toSYM 
%token	trapSYM 
%token  unitSYM
%token	untilSYM 
%token	usingSYM 
%token	whenSYM 
%token	whileSYM 
%token	writeSYM
%token  qreadSYM
%token  qwriteSYM

%token	<inum>		rnSYM rsSYM tnrnSYM tnrsSYM tsrnSYM tonrsSYM tsrsSYM tsrsnSYM lenSYM
%token	<dubbel>	floatnumSYM
%token	<id>		idSYM intidSYM stringidSYM
%token	<num>		intnumSYM
%token	<str>		remSYM stringSYM

%left	andSYM orSYM eorSYM andthenSYM orthenSYM
%left	eqlSYM neqSYM lssSYM gtrSYM leqSYM geqSYM
%left	plusSYM minusSYM
%left	timesSYM divideSYM inSYM divSYM modSYM
%right	powerSYM
%left	USIGN

%type	<id>		optid numid id optid2
%type	<str>		optrem
%type	<expptr>	exp_list lval_list
%type	<dimptr>	dim_list dim_item local_list local_item
%type	<dimensionptr>	dim_ensions opt_dim_ensions dim_ension_list dim_ension
%type	<exp>		optstep optexp lvalue numlvalue numlvalue2 strlvalue
%type	<exp>		exp numexp stringexp xid numexp2 stringexp2 opt_stringexp
%type	<exp>		string_factor strlvalue2 optnumlvalue opt_arg
%type	<extptr>	opt_external
%type	<twoexp>	file_designator io_designator substr_spec substr_spec2
%type	<twoexpp>	optfile
%type	<inum>		optclosed optread_only relop pr_sep optpr_sep 
%type	<inum>		todownto nassign sassign assign1 assign2 plusorminus
%type	<imod>		input_modifier
%type	<parmptr>	procfunc_head parmlist parmitem 
%type	<printptr>	print_list prnum_list
%type	<importptr>	import_list
%type	<oneparm>	oneparm
%type	<openrec>	open_type
%type	<openrec>	queue_type
%type	<whenptr>	when_list when_numitem when_stritem when_numlist 
%type	<whenptr>	when_strlist
%type	<assignptr>	assign_list assign_item

%type	<pcl_modern>	comal_line
%type	<pcl_modern>	program_line complex_stat simple_stat complex_1word
%type	<pcl_modern>	simple_1word case_stat data_stat elif_stat for_stat
%type	<pcl_modern>	func_stat if_stat proc_stat until_stat when_stat
%type	<pcl_modern>	while_stat label_stat close_stat del_stat dim_stat
%type	<pcl_modern>	exec_stat import_stat input_stat open_stat os_stat
%type	<pcl_modern>	print_stat read_stat restore_stat return_stat
%type	<pcl_modern>	select_out_stat stop_stat sys_stat write_stat assign_stat
%type	<pcl_modern>	select_in_stat exit_stat cursor_stat chdir_stat
%type	<pcl_modern>	rmdir_stat mkdir_stat repeat_stat
%type	<pcl_modern>	local_stat trap_stat dir_stat unit_stat draw_stat play_stat tone_stat sleep_stat
%type	<pcl_modern>	spawn_stat wait_stat

%type	<pcl_modern>	optsimple_stat

%start	a_comal_line

%%

a_comal_line	:	comal_line eolnSYM
			{
				c_line_modern = (comal::ComalLine*)$1;
				c_line.cmd=0;  /* legacy path: cmd cleared; content in c_line_modern */
				YYACCEPT;
			}
		|	error eolnSYM
			{
				p_error("Syntax error");
				yyerrok;
				c_line.cmd=0;
				c_line_modern = nullptr;
				YYACCEPT;
			}
		;
		
comal_line	:	intnumSYM program_line optrem
			{
				comal::ComalLine* cl = (comal::ComalLine*)$2;
				cl->setLineData(new comal::ComalLineData($1, 0, $3));
				cl->setLinePtr(nullptr);
				$$ = (void*)cl;
			}
		|	complex_stat optrem
			{
				comal::ComalLine* cl = (comal::ComalLine*)$1;
				if ($2) cl->setLineData(new comal::ComalLineData(0, 0, $2));
				$$ = (void*)cl;
			}
		|	simple_stat optrem
			{
				comal::ComalLine* cl = (comal::ComalLine*)$1;
				if ($2) cl->setLineData(new comal::ComalLineData(0, 0, $2));
				$$ = (void*)cl;
			}
		|	optrem
			{
				comal::ComalLine* cl = comal::build_empty_line();
				if ($1) cl->setLineData(new comal::ComalLineData(0, 0, $1));
				$$ = (void*)cl;
			}
		;
		
optrem		:	remSYM
		|	/* epsilon */
			{
				$$=NULL;
			}
		;
program_line	:	complex_stat
		|	simple_stat
		|	/* epsilon */
			{
				$$ = (void*)comal::build_empty_line();
			}
		;
		

complex_stat	:	case_stat
		| data_stat
		| elif_stat
		| exit_stat
		| for_stat
		| func_stat
		| if_stat
		| proc_stat
		| until_stat
		| draw_stat
		| when_stat
		|	while_stat
		|	repeat_stat
		|	label_stat
		|	complex_1word
		;
		
simple_stat	:	close_stat
		|	chdir_stat
		|	cursor_stat
		|	del_stat
		|	dim_stat
		|	dir_stat
		|	local_stat
		|	exec_stat
		|	import_stat
		|	input_stat
		|	mkdir_stat
		|	open_stat
		|	os_stat
		|	print_stat
		|	read_stat
		|	restore_stat
		|	return_stat
		|	rmdir_stat
		|	sleep_stat
		| 	spawn_stat
		| 	wait_stat
		|	select_out_stat
		|	select_in_stat
		|	stop_stat
		|	sys_stat
		|	play_stat
		|	tone_stat
		|	trap_stat
		|	unit_stat
		|	write_stat
		|	xid
			{
				$$ = (void*)comal::build_exec_line(comal::convert_expression($1));
			}
		|	assign_stat
		|	simple_1word
		;

complex_1word	:	elseSYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::Else);
			}
		|	endcaseSYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::EndCase);
			}
		|	endfuncSYM optid
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::EndFunc);
			}
		|	endifSYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::EndIf);
			}
		|	loopSYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::Loop);
			}
		|	endloopSYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::EndLoop);
			}
		|	endprocSYM optid2
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::EndProc);
			}
		|	endwhileSYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::EndWhile);
			}
		|	endforSYM optnumlvalue
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::EndFor);
			}
		|	otherwiseSYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::Otherwise);
			}
		|	repeatSYM
			{
				$$ = (void*)comal::build_repeat_line(comal::IfWhileRec{nullptr, nullptr});
			}
		|	trapSYM
			{
				$$ = (void*)comal::build_trap_line(comal::TrapRec{0});
			}
		|	handlerSYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::Handler);
			}
		|	endtrapSYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::EndTrap);
			}
		;

simple_1word	:	nullSYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::Null);
			}
		|	endSYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::End);
			}
		|	exitSYM
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Exit, nullptr);
			}
		|	pageSYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::Page);
			}
		|	retrySYM
			{
				$$ = (void*)comal::build_simple_keyword_line(comal::StatementType::Retry);
			}
		;
		
case_stat	:	caseSYM exp optof
			{
				$$ = (void*)comal::build_case_line(comal::convert_expression($2));
			}
		;
		
close_stat	:	closeSYM
			{
				$$ = (void*)comal::build_close_line(nullptr);
			}
		|	closeSYM optfileS exp_list
			{
				$$ = (void*)comal::build_close_line(
					comal::convert_exp_list(PARS_REVERSE(struct exp_list, $3)));
			}
		;

cursor_stat	:	cursorSYM numexp commaSYM numexp
			{
				$$ = (void*)comal::build_cursor_line(
					comal::convert_expression($2),
					comal::convert_expression($4));
			}
		;
		
chdir_stat	:	chdirSYM stringexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Chdir,
					comal::convert_expression($2));
			}
		;

rmdir_stat	:	rmdirSYM stringexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Rmdir,
					comal::convert_expression($2));
			}
		;

mkdir_stat	:	mkdirSYM stringexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Mkdir,
					comal::convert_expression($2));
			}
		;

data_stat	:	dataSYM exp_list
			{
				$$ = (void*)comal::build_data_line(
					comal::convert_exp_list(PARS_REVERSE(struct exp_list, $2)));
			}
		;

draw_stat	:	drawSYM exp_list
			{
				struct exp_list* rev = PARS_REVERSE(struct exp_list, $2);
				/* Auto-quote: if the first expression is a bare
				   identifier (no subscripts), treat it as a
				   string constant — e.g. DRAW circle, 100, 200, 50
				   becomes DRAW "circle", 100, 200, 50 */
				struct exp_list *first = rev;
				if (first && first->exp) {
					struct expression *inner = first->exp;
					if (inner->optype == T_EXP_IS_NUM)
						inner = inner->e.exp;
					if (inner->optype == T_ID &&
					    inner->e.expid.exproot == NULL) {
						first->exp = pars_exp_string_from_name(
							inner->e.expid.id->name);
					}
				}
				$$ = (void*)comal::build_draw_line(comal::convert_exp_list(rev));
			}
		;

	tone_stat	:	toneSYM exp_list
				{
				$$ = (void*)comal::build_tone_line(
					comal::convert_exp_list(PARS_REVERSE(struct exp_list, $2)));
			}
			;

	play_stat	:	playSYM exp_list
				{
				$$ = (void*)comal::build_play_line(
					comal::convert_exp_list(PARS_REVERSE(struct exp_list, $2)));
			}
			;

	sleep_stat	:	sleepSYM exp_list
			{
			$$ = (void*)comal::build_sleep_line(
				comal::convert_exp_list(PARS_REVERSE(struct exp_list, $2)));
		}
		;

del_stat	:	delSYM stringexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Del,
					comal::convert_expression($2));
			}
		;

dir_stat	:	dirSYM opt_stringexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Dir,
					comal::convert_expression($2));
			}
		;

unit_stat	:	unitSYM stringexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Unit,
					comal::convert_expression($2));
			}
		;


local_stat	:	localSYM local_list
			{
				$$ = (void*)comal::build_local_line(
					comal::convert_dim_list(PARS_REVERSE(struct dim_list, $2)));
			}
		;
local_list	:	local_list commaSYM local_item
			{
				$$=$3;
				$$->next=$1;
			}
		|	local_item
			{
				$$=$1;
				$$->next=NULL;
			}
		;
		
local_item	:	numid opt_dim_ensions
			{
				$$=pars_dimlist_item($1,NULL,$2);
			}
		|	stringidSYM
			{
				$$=pars_dimlist_item($1,NULL,NULL);
			}
		|	stringidSYM ofSYM numexp
			{
				$$=pars_dimlist_item($1,$3,NULL);
			}
		|	stringidSYM dim_ensions of numexp
			{
				$$=pars_dimlist_item($1,$4,$2);
			}
		|	stringidSYM dim_ensions
			{
				$$=pars_dimlist_item($1,NULL,$2);
			}
		;


dim_stat	:	dimSYM dim_list
			{
				$$ = (void*)comal::build_dim_line(
					comal::convert_dim_list(PARS_REVERSE(struct dim_list, $2)));
			}
		;
		
dim_list	:	dim_list commaSYM dim_item
			{
				$$=$3;
				$$->next=$1;
			}
		|	dim_item
			{
				$$=$1;
				$$->next=NULL;
			}
		;
		
dim_item	:	numid dim_ensions
			{
				$$=pars_dimlist_item($1,NULL,$2);
			}
		|	stringidSYM ofSYM numexp
			{
				$$=pars_dimlist_item($1,$3,NULL);
			}
		|	stringidSYM dim_ensions of numexp
			{
				$$=pars_dimlist_item($1,$4,$2);
			}
		|	stringidSYM dim_ensions
			{
				$$=pars_dimlist_item($1,NULL,$2);
			}
		;

of		:	ofSYM
		|	timesSYM
		;

opt_dim_ensions	:	dim_ensions
		|	/* epsilon */
			{
				$$=NULL;
			}
		;
				
dim_ensions	:	lparenSYM dim_ension_list rparenSYM
			{
				$$=$2;
			}
		;
		
dim_ension_list	:	dim_ension_list commaSYM dim_ension
			{
				$$=$3;
				$$->next=$1;
			}
		|	dim_ension
			{
				$$=$1;
				$$->next=NULL;
			}
		;
		
dim_ension	:	numexp
			{
				$$=PARS_ALLOC(struct dim_ension);
				$$->bottom=NULL;
				$$->top=$1;
			}
		|	numexp colonSYM numexp
			{
				$$=PARS_ALLOC(struct dim_ension);
				$$->bottom=$1;
				$$->top=$3;
			}
		|	numexp becminusSYM numexp
			{
				$$=PARS_ALLOC(struct dim_ension);
				$$->bottom=$1;
				$$->top=pars_exp_unary(minusSYM,$3);
			}
		;

elif_stat	:	elifSYM numexp optthen
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Elif,
					comal::convert_expression($2));
			}
		;

exit_stat	:	exitSYM ifwhen numexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Exit,
					comal::convert_expression($3));
			}
		;
		
ifwhen		:	ifSYM
		|	whenSYM
		;
		
exec_stat	:	execSYM xid
			{
				$$ = (void*)comal::build_exec_line(comal::convert_expression($2));
			}
		;

spawn_stat	:	spawnSYM xid
			{
				$$ = (void*)comal::build_spawn_line(comal::convert_expression($2));
			}
		|	spawnSYM numexp colonSYM xid
			{
				$$ = (void*)comal::build_spawn_handle_line(
					comal::convert_expression($2),
					comal::convert_expression($4));
			}
		;

wait_stat	:	waitSYM
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Wait, nullptr);
			}
		|	waitSYM numexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Wait,
					comal::convert_expression($2));
			}
		;

for_stat	:	forSYM numlvalue assign1 numexp todownto numexp optstep optdo optsimple_stat
			{
				comal::ForRec fr;
				fr.lval = comal::convert_expression($2);
				fr.from = comal::convert_expression($4);
				fr.mode = $5;
				fr.to   = comal::convert_expression($6);
				fr.step = comal::convert_expression($7);
				fr.stat = (comal::ComalLine*)$9;
				$$ = (void*)comal::build_for_line(std::move(fr));
			}
		;

todownto	:	toSYM
			{
				$$=toSYM;
			}
		|	downtoSYM
			{
				$$=downtoSYM;
			}
		;
		
optstep		:	stepSYM numexp
			{
				$$=$2;
			}
		|	/* epsilon */
			{
				$$=NULL;
			}
		;
		
func_stat	:	funcSYM id procfunc_head optclosed opt_external
			{
				comal::ProcFuncRec pf;
				pf.id       = $2;
				pf.parmroot = comal::convert_parm_list(PARS_REVERSE(struct parm_list, $3));
				pf.closed   = $4;
				pf.external = comal::convert_ext_rec($5);
				$$ = (void*)comal::build_func_line(std::move(pf));
			}
		;

if_stat		:	ifSYM numexp optthen optsimple_stat
			{
				$$ = (void*)comal::build_if_line(
					comal::IfWhileRec{comal::convert_expression($2), (comal::ComalLine*)$4});
			}
		;
		
import_stat	:	importSYM id colonSYM import_list
			{
				comal::ImportRec ir;
				ir.id         = $2;
				ir.importroot = comal::convert_import_list(PARS_REVERSE(struct import_list, $4));
				$$ = (void*)comal::build_import_line(std::move(ir));
			}
		|	importSYM import_list
			{
				comal::ImportRec ir;
				ir.id         = nullptr;
				ir.importroot = comal::convert_import_list(PARS_REVERSE(struct import_list, $2));
				$$ = (void*)comal::build_import_line(std::move(ir));
			}
		;
		
import_list	:	import_list commaSYM oneparm		
			{
				$$=PARS_ALLOC(struct import_list);
				$$->id=$3.id;
				$$->array=$3.array;
				$$->next=$1;				
			}
		|	oneparm
			{
				$$=PARS_ALLOC(struct import_list);
				$$->id=$1.id;
				$$->array=$1.array;
				$$->next=NULL;
			}
		;

input_stat	:	inputSYM input_modifier lval_list
			{
				comal::InputRec ir;
				if ($2 == nullptr) {
					ir.modifier = nullptr;
				} else if ($2->type == fileSYM) {
					ir.modifier = new comal::InputModifier(fileSYM,
						comal::TwoExp{comal::convert_expression($2->data.twoexp.exp1),
						              comal::convert_expression($2->data.twoexp.exp2)});
				} else {
					ir.modifier = new comal::InputModifier(stringSYM, $2->data.str);
				}
				ir.lvalroot = comal::convert_exp_list(PARS_REVERSE(struct exp_list, $3));
				$$ = (void*)comal::build_input_line(std::move(ir));
			}
		;
		
input_modifier	:	io_designator
			{
				$$=PARS_ALLOC(struct input_modifier);
				$$->type=fileSYM;
				$$->data.twoexp=$1;
			}
		|	stringSYM colonSYM
			{
				$$=PARS_ALLOC(struct input_modifier);
				$$->type=stringSYM;
				$$->data.str=$1;
			}
		|	/* epsilon */
			{
				$$=NULL;
			}
		;

open_stat	:	openSYM fileSYM numexp commaSYM stringexp commaSYM open_type
			{
				comal::OpenRec orec;
				orec.type      = $7.type;
				orec.reclen    = comal::convert_expression($7.reclen);
				orec.read_only = $7.read_only;
				orec.filenum   = comal::convert_expression($3);
				orec.filename  = comal::convert_expression($5);
				$$ = (void*)comal::build_open_line(std::move(orec));
			}
		|	openSYM queueSYM numexp commaSYM stringexp commaSYM queue_type
			{
				comal::OpenRec orec;
				orec.type      = $7.type;
				orec.reclen    = nullptr;
				orec.read_only = 0;
				orec.filenum   = comal::convert_expression($3);
				orec.filename  = comal::convert_expression($5);
				$$ = (void*)comal::build_open_line(std::move(orec));
			}
		;
		
open_type	:	readSYM
			{
				$$.type=readSYM;
				$$.reclen=NULL;
				$$.read_only=0;
			}
		|	writeSYM
			{
				$$.type=writeSYM;
				$$.reclen=NULL;
				$$.read_only=0;
			}
		|	appendSYM
			{
				$$.type=appendSYM;
				$$.reclen=NULL;
				$$.read_only=0;
			}
		|	randomSYM numexp optread_only
			{
				$$.type=randomSYM;
				$$.reclen=$2;
				$$.read_only=$3;
			}
		;

queue_type	:	readSYM
			{
				$$.type=qreadSYM;
				$$.reclen=NULL;
				$$.read_only=0;
			}
		|	writeSYM
			{
				$$.type=qwriteSYM;
				$$.reclen=NULL;
				$$.read_only=0;
			}
		;

os_stat		:	osSYM stringexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Os,
					comal::convert_expression($2));
			}
		;

print_stat	:	printi
			{
				comal::PrintRec pr;
				pr.modifier  = nullptr;
				pr.printroot = nullptr;
				pr.pr_sep    = 0;
				$$ = (void*)comal::build_print_line(std::move(pr));
			}
		|	printi print_list optpr_sep
			{
				comal::PrintRec pr;
				pr.modifier  = nullptr;
				pr.printroot = comal::convert_print_list(PARS_REVERSE(struct print_list, $2));
				pr.pr_sep    = $3;
				$$ = (void*)comal::build_print_line(std::move(pr));
			}
		|	printi usingSYM stringexp colonSYM prnum_list optpr_sep
			{
				comal::PrintRec pr;
				pr.modifier  = new comal::PrintModifier(usingSYM, comal::convert_expression($3));
				pr.printroot = comal::convert_print_list(PARS_REVERSE(struct print_list, $5));
				pr.pr_sep    = $6;
				$$ = (void*)comal::build_print_line(std::move(pr));
			}
		|	printi io_designator print_list
			{
				comal::PrintRec pr;
				pr.modifier  = new comal::PrintModifier(fileSYM,
					comal::TwoExp{comal::convert_expression($2.exp1),
					              comal::convert_expression($2.exp2)});
				pr.printroot = comal::convert_print_list(PARS_REVERSE(struct print_list, $3));
				pr.pr_sep    = 0;
				$$ = (void*)comal::build_print_line(std::move(pr));
			}
		;
		
printi		:	printSYM
		|	semicolonSYM
		;
		
prnum_list	:	prnum_list pr_sep numexp
			{
				$$=pars_printlist_item($2,$3,$1);
			}
		|	numexp
			{
				$$=pars_printlist_item(0,$1,NULL);
			}
		;
		
print_list	:	print_list pr_sep exp
			{
				$$=pars_printlist_item($2,$3,$1);
			}
		|	exp
			{
				$$=pars_printlist_item(0,$1,NULL);
			}
		;

pr_sep		:	commaSYM
			{
				$$=commaSYM;
			}
		|	semicolonSYM
			{
				$$=semicolonSYM;
			}
		;
		
optpr_sep	:	pr_sep
		|	/* epsilon */
			{
				$$=0;
			}
		;
		
proc_stat	:	procSYM idSYM procfunc_head optclosed opt_external
			{
				comal::ProcFuncRec pf;
				pf.id       = $2;
				pf.parmroot = comal::convert_parm_list(PARS_REVERSE(struct parm_list, $3));
				pf.closed   = $4;
				pf.external = comal::convert_ext_rec($5);
				$$ = (void*)comal::build_proc_line(std::move(pf));
			}
		;

read_stat	:	readSYM optfile lval_list
			{
				comal::ReadRec rr;
				if ($2) {
					rr.modifier = new comal::TwoExp{
						comal::convert_expression($2->exp1),
						comal::convert_expression($2->exp2)};
				} else {
					rr.modifier = nullptr;
				}
				rr.lvalroot = comal::convert_exp_list(PARS_REVERSE(struct exp_list, $3));
				$$ = (void*)comal::build_read_line(std::move(rr));
			}
		;

restore_stat	:	restoreSYM optid2
			{
				$$ = (void*)comal::build_restore_line($2);
			}
		;

return_stat	:	returnSYM optexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Return,
					comal::convert_expression($2));
			}
		;

select_out_stat	:	select_outputSYM stringexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Select_Output,
					comal::convert_expression($2));
			}
		;


select_in_stat	:	select_inputSYM stringexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Select_Input,
					comal::convert_expression($2));
			}
		;

stop_stat	:	stopSYM optexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Stop,
					comal::convert_expression($2));
			}
		|	stopSYM spawnSYM numexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::StopSpawn,
					comal::convert_expression($3));
			}
		;

sys_stat	:	sysSYM exp_list
			{
				/* SYS maps to StatementType::Os with an ExpList* payload */
				comal::ExpList* args = comal::convert_exp_list(PARS_REVERSE(struct exp_list, $2));
				$$ = (void*)new comal::ComalLine(nullptr, comal::StatementType::Os, args);
			}
		;

until_stat	:	untilSYM numexp
			{
				$$ = (void*)comal::build_single_exp_line(comal::StatementType::Until,
					comal::convert_expression($2));
			}
		;

trap_stat	:	trapSYM escSYM plusorminus
			{
				$$ = (void*)comal::build_trap_line(comal::TrapRec{$3});
			}
		;		

plusorminus	:	plusSYM
			{
				$$=plusSYM;
			}
		|	minusSYM
			{
				$$=minusSYM;
			}
		;
				
when_stat	:	whenSYM when_list
			{
				$$ = (void*)comal::build_when_line(
					comal::convert_when_list(PARS_REVERSE(struct when_list, $2)));
			}
		;

when_list	:	when_numlist
		|	when_strlist
		;
				
when_numlist	:	when_numlist commaSYM when_numitem
			{
				$$=$3;
				$$->next=$1;
			}
		|	when_numitem
		;
		
when_numitem	:	relop numexp
			{
				$$=pars_whenlist_item($1,$2,NULL);
			}
		|	numexp
			{
				$$=pars_whenlist_item(eqlSYM,$1,NULL);
			}
		;
				
when_strlist	:	when_strlist commaSYM when_stritem
			{
				$$=$3;
				$$->next=$1;
			}
		|	when_stritem
		;
		
when_stritem	:	relop stringexp
			{
				$$=pars_whenlist_item($1,$2,NULL);
			}
		|	stringexp
			{
				$$=pars_whenlist_item(eqlSYM,$1,NULL);
			}
		|	inSYM stringexp
			{
				$$=pars_whenlist_item(inSYM,$2,NULL);
			}
		;
		
relop		:	gtrSYM
			{
				$$=gtrSYM;
			}
		|	lssSYM
			{
				$$=lssSYM;
			}
		|	eqlSYM
			{
				$$=eqlSYM;
			}
		|	neqSYM
			{
				$$=neqSYM;
			}
		|	geqSYM
			{
				$$=geqSYM;
			}
		|	leqSYM
			{
				$$=leqSYM;
			}
		;

while_stat	:	whileSYM numexp optdo optsimple_stat
			{
				$$ = (void*)comal::build_while_line(
					comal::IfWhileRec{comal::convert_expression($2), (comal::ComalLine*)$4});
			}
		;

repeat_stat	:	repeatSYM simple_stat untilSYM numexp
			{
				$$ = (void*)comal::build_repeat_line(
					comal::IfWhileRec{comal::convert_expression($4), (comal::ComalLine*)$2});
			}
		;

write_stat	:	writeSYM file_designator exp_list
			{
				comal::WriteRec wr;
				wr.twoexp  = comal::TwoExp{comal::convert_expression($2.exp1),
				                           comal::convert_expression($2.exp2)};
				wr.exproot = comal::convert_exp_list(PARS_REVERSE(struct exp_list, $3));
				$$ = (void*)comal::build_write_line(std::move(wr));
			}
		;

assign_stat	:	assign_list
			{
				$$ = (void*)comal::build_assign_line(
					comal::convert_assign_list(PARS_REVERSE(struct assign_list, $1)));
			}
		;
		
assign_list	:	assign_list semicolonSYM assign_item
			{
				$$=$3;
				$$->next=$1;
			}
		|	assign_item
			{
				$$->next=NULL;
			}
		;
		
assign_item	:	numlvalue nassign numexp
			{
				$$=pars_assign_item($2,$1,$3);
			}
		|	strlvalue sassign stringexp
			{
				$$=pars_assign_item($2,$1,$3);
			}
		;

nassign		:	assign1
		|	assign2
		;

sassign		:	assign1
		|	becplusSYM
			{
				$$=becplusSYM;
			}
		;
				
assign1		:	eqlSYM
			{
				$$=becomesSYM;
			}
		|	becomesSYM
			{
				$$=becomesSYM;
			}
		;
		
assign2		:	becplusSYM
			{
				$$=becplusSYM;
			}
		|	becminusSYM
			{
				$$=becminusSYM;
			}
		;
		
label_stat	:	idSYM colonSYM
			{
				$$ = (void*)comal::build_label_line($1);
			}
		;
		
xid		:	idSYM
			{
				$$=pars_exp_id(idSYM,$1,NULL);
			}
		|	idSYM lparenSYM exp_list rparenSYM
			{
				$$=pars_exp_id(idSYM,$1,$3);
			}
		|	idSYM lparenSYM opt_commalist rparenSYM
			{
				$$=pars_exp_array(idSYM,$1,T_ARRAY);
			}
		;

exp		:	numexp
		|	stringexp
		;
				
numexp		:	numexp2
			{
				$$=pars_exp_num($1);
			}
		;
		
numexp2		:	numexp2 eqlSYM numexp2
			{
				$$=pars_exp_binary(eqlSYM,$1,$3);
			}
		|	numexp2 neqSYM numexp2		
			{
				$$=pars_exp_binary(neqSYM,$1,$3);
			}
		|	numexp2 lssSYM numexp2		
			{
				$$=pars_exp_binary(lssSYM,$1,$3);
			}
		|	numexp2 gtrSYM numexp2		
			{
				$$=pars_exp_binary(gtrSYM,$1,$3);
			}
		|	numexp2 leqSYM numexp2		
			{
				$$=pars_exp_binary(leqSYM,$1,$3);
			}
		|	numexp2 geqSYM numexp2		
			{
				$$=pars_exp_binary(geqSYM,$1,$3);
			}
		|	numexp2 andSYM numexp2		
			{
				$$=pars_exp_binary(andSYM,$1,$3);
			}
		|	numexp2 andthenSYM numexp2		
			{
				$$=pars_exp_binary(andthenSYM,$1,$3);
			}
		|	numexp2 orSYM numexp2		
			{
				$$=pars_exp_binary(orSYM,$1,$3);
			}
		|	numexp2 orthenSYM numexp2		
			{
				$$=pars_exp_binary(orthenSYM,$1,$3);
			}
		|	numexp2 eorSYM numexp2		
			{
				$$=pars_exp_binary(eorSYM,$1,$3);
			}
		|	numexp2 plusSYM numexp2		
			{
				$$=pars_exp_binary(plusSYM,$1,$3);
			}
		|	numexp2 minusSYM numexp2		
			{
				$$=pars_exp_binary(minusSYM,$1,$3);
			}
		|	numexp2 timesSYM numexp2		
			{
				$$=pars_exp_binary(timesSYM,$1,$3);
			}
		|	numexp2 divideSYM numexp2		
			{
				$$=pars_exp_binary(divideSYM,$1,$3);
			}
		|	numexp2 powerSYM numexp2		
			{
				$$=pars_exp_binary(powerSYM,$1,$3);
			}
		|	numexp2 divSYM numexp2		
			{
				$$=pars_exp_binary(divSYM,$1,$3);
			}
		|	numexp2 modSYM numexp2		
			{
				$$=pars_exp_binary(modSYM,$1,$3);
			}
		|	stringexp2 eqlSYM stringexp2
			{
				$$=pars_exp_binary(eqlSYM,$1,$3);
			}
		|	stringexp2 neqSYM stringexp2
			{
				$$=pars_exp_binary(neqSYM,$1,$3);
			}
		|	stringexp2 lssSYM stringexp2
			{
				$$=pars_exp_binary(lssSYM,$1,$3);
			}
		|	stringexp2 gtrSYM stringexp2
			{
				$$=pars_exp_binary(gtrSYM,$1,$3);
			}
		|	stringexp2 leqSYM stringexp2
			{
				$$=pars_exp_binary(leqSYM,$1,$3);
			}
		|	stringexp2 geqSYM stringexp2
			{
				$$=pars_exp_binary(geqSYM,$1,$3);
			}
		|	stringexp2 inSYM stringexp2
			{
				$$=pars_exp_binary(inSYM,$1,$3);
			}
		|	minusSYM numexp2 %prec USIGN
			{
				$$=pars_exp_unary(minusSYM,$2);
			}
		|	plusSYM numexp2 %prec USIGN
			{
				$$=pars_exp_unary(plusSYM,$2);
			}
		|	intnumSYM
			{
				$$=pars_exp_int($1);
			}
		|	floatnumSYM
			{
				$$=pars_exp_float(&$1);
			}
		|	numlvalue2
		|	tsrnSYM lparenSYM stringexp2 rparenSYM
			{
				$$=pars_exp_unary($1,$3);
			}
		|	lenSYM lparenSYM stringexp2 rparenSYM
			{
				$$=pars_exp_unary($1,$3);
			}
		|	lenSYM lparenSYM numexp2 rparenSYM
			{
				$$=pars_exp_unary($1,$3);
			}
		|	tnrnSYM lparenSYM numexp2 rparenSYM
			{
				$$=pars_exp_unary($1,$3);
			}
		|	rndSYM
			{
				$$=pars_exp_binary(_RND,NULL,NULL);
			}
		|	rndSYM lparenSYM numexp2 rparenSYM
			{
				$$=pars_exp_binary(_RND,NULL,$3);
			}
		|	rndSYM lparenSYM numexp2 commaSYM numexp2 rparenSYM
			{
				$$=pars_exp_binary(_RND,$3,$5);
			}
		|	rnSYM
			{
				$$=pars_exp_const($1);
			}
		|	sysSYM lparenSYM exp_list rparenSYM
			{
				$$=pars_exp_sys(sysSYM,T_SYS,$3);
			}
		|	lparenSYM numexp2 rparenSYM
			{
				$$=pars_exp_unary(lparenSYM,$2);
			}
		;

stringexp	:	stringexp2
			{
				$$=pars_exp_str($1);
			}
		;

stringexp2	:	stringexp2 plusSYM string_factor
			{
				$$=pars_exp_binary(plusSYM,$1,$3);
			}
		|	string_factor
		|	stringexp2 timesSYM numexp2
			{
				$$=pars_exp_binary(timesSYM,$1,$3);
			}
		;

opt_stringexp	:	stringexp
		|	/* epsilon */
			{
				$$=NULL;
			}
		;

string_factor	:	strlvalue2
		|	string_factor substr_spec
			{
				$$=pars_exp_substr($1,&$2);
			}
		|	tnrsSYM lparenSYM numexp2 rparenSYM
			{
				$$=pars_exp_unary($1,$3);
			}
		|	tsrsSYM lparenSYM stringexp2 rparenSYM
			{
				$$=pars_exp_unary($1,$3);
			}
		|	rsSYM
			{
				$$=pars_exp_const($1);
			}
		|	tonrsSYM opt_arg
			{
				$$=pars_exp_unary($1,$2);
			}
		|	stringSYM
			{
				$$=pars_exp_string($1);
			}
		|	syssSYM lparenSYM exp_list rparenSYM
			{
				$$=pars_exp_sys(syssSYM,T_SYSS,$3);
			}
		|	tsrsnSYM lparenSYM exp_list rparenSYM
			{
			$$=pars_exp_sys($1,T_SYSS,$3);
			}
		|	lparenSYM stringexp2 rparenSYM
			{
				$$=pars_exp_unary(lparenSYM,$2);
			}
		;

opt_arg		:	lparenSYM numexp2 rparenSYM
			{
				$$=$2;
			}
		|	/* epsilon */
			{
				$$=NULL;
			}
		;
				
substr_spec	:	lparenSYM substr_spec2 rparenSYM
			{
				$$=$2;
			}
		;
		
substr_spec2	:	numexp colonSYM numexp
			{
				$$.exp1=$1;
				$$.exp2=$3;
			}
		|	colonSYM numexp
			{
				$$.exp1=NULL;
				$$.exp2=$2;
			}
		|	numexp colonSYM
			{
				$$.exp1=$1;
				$$.exp2=NULL;
			}
		|	colonSYM numexp colonSYM
			{
				$$.exp1=$2;
				$$.exp2=$2;
			}
		;
	
optnumlvalue	:	numlvalue
		|	/* epsilon */
			{
				$$=NULL;
			}
		;
			
optexp		:	exp
		|	/* epsilon */
			{
				$$=NULL;
			}	
		;

optid		:	id
		|	/* epsilon */
			{
				$$=NULL;
			}
		;

optid2		:	idSYM
		|	/* epsilon */
			{
				$$=NULL;
			}
		;
		
optfile		:	file_designator
			{
				$$=PARS_ALLOC(struct two_exp);
				
				*($$)=$1;
			}
		|	/* epsilon */
			{	
				$$=NULL;
			}
		;

optfileS	:	fileSYM
		|	queueSYM
		|	/* epsilon */
		;
				
lval_list	:	lval_list commaSYM lvalue
			{
				$$=pars_explist_item($3,$1);
			}
		|	lvalue
			{
				$$=pars_explist_item($1,NULL);
			}
		;
		
lvalue		:	numlvalue
		|	strlvalue
		;
	
numlvalue	:	numlvalue2
			{
				if (!exp_list_of_nums($1->e.expid.exproot))
					pars_error("Indices of numeric lvalue \"%s\" must be numerics",$1->e.expid.id->name);
			}
		;
			
numlvalue2	:	xid
		|	intidSYM
			{
				$$=pars_exp_id(intidSYM,$1,NULL);
			}
		|	intidSYM lparenSYM exp_list rparenSYM
			{
				$$=pars_exp_id(intidSYM,$1,$3);
			}
		|	intidSYM lparenSYM opt_commalist rparenSYM
			{
				$$=pars_exp_array(intidSYM,$1,T_ARRAY);
			}
		;
		
strlvalue	:	strlvalue2
			{
				if (!exp_list_of_nums($1->e.expsid.exproot))
					pars_error("Indices of string lvalue \"%s\" must be numerics",$1->e.expsid.id->name);
			}
		;
		
strlvalue2	:	stringidSYM
			{
				$$=pars_exp_sid($1,NULL,NULL);
			}
		|	stringidSYM lparenSYM exp_list rparenSYM
			{
				$$=pars_exp_sid($1,$3,NULL);
			}
		|	stringidSYM substr_spec
			{
				$$=pars_exp_sid($1,NULL,&$2);
			}
		|	stringidSYM lparenSYM exp_list rparenSYM substr_spec
			{
				$$=pars_exp_sid($1,$3,&$5);
			}
		|	stringidSYM lparenSYM opt_commalist rparenSYM
			{
				$$=pars_exp_array(intidSYM,$1,T_SARRAY);
			}
		;
		
file_designator	:	fileSYM numexp colonSYM
			{
				$$.exp1=$2;
				$$.exp2=NULL;
			}
		|	fileSYM numexp commaSYM numexp colonSYM
			{
				$$.exp1=$2;
				$$.exp2=$4;
			}
		;

io_designator	:	fileSYM numexp colonSYM
			{
				$$.exp1=$2;
				$$.exp2=NULL;
			}
		|	fileSYM numexp commaSYM numexp colonSYM
			{
				$$.exp1=$2;
				$$.exp2=$4;
			}
		|	queueSYM numexp colonSYM
			{
				$$.exp1=$2;
				$$.exp2=NULL;
			}
		|	queueSYM numexp commaSYM numexp colonSYM
			{
				$$.exp1=$2;
				$$.exp2=$4;
			}
		;

opt_external	:	externalSYM stringexp
			{
				$$=PARS_ALLOC(struct ext_rec);
				
				$$->dynamic=0;
				$$->filename=$2;
				$$->seg=NULL;
			}
		|	dynamicSYM externalSYM stringexp
			{
				$$=PARS_ALLOC(struct ext_rec);
				
				$$->dynamic=dynamicSYM;
				$$->filename=$3;
				$$->seg=NULL;
			}
		|	staticSYM externalSYM stringexp
			{
				$$=PARS_ALLOC(struct ext_rec);
				
				$$->dynamic=staticSYM;
				$$->filename=$3;
				$$->seg=NULL;
			}
		|	/* epsilon */
			{
				$$=NULL;
			}
		;
		
procfunc_head	:	lparenSYM parmlist rparenSYM
			{
				$$=$2;
			}
		|	/* epsilon */
			{
				$$=NULL;
			}
		;
		
parmlist	:	parmlist commaSYM parmitem
			{
				$$=$3;
				$$->next=$1;
			}
		|	parmitem
			{
				$$=$1;
				$$->next=NULL;
			}
		;
		
parmitem	:	oneparm
			{
				$$=PARS_ALLOC(struct parm_list);
				$$->id=$1.id;
				$$->array=$1.array;
				$$->ref=0;
			}
		|	refSYM oneparm
			{
				$$=PARS_ALLOC(struct parm_list);
				$$->id=$2.id;
				$$->array=$2.array;
				$$->ref=refSYM;
			}
		|	nameSYM id
			{
				$$=PARS_ALLOC(struct parm_list);
				$$->id=$2;
				$$->array=0;
				$$->ref=nameSYM;
			}
		|	procSYM idSYM
			{
				$$=PARS_ALLOC(struct parm_list);
				$$->id=$2;
				$$->array=0;
				$$->ref=procSYM;
			}
		|	funcSYM id
			{
				$$=PARS_ALLOC(struct parm_list);
				$$->id=$2;
				$$->array=0;
				$$->ref=funcSYM;
			}	
		;
		
oneparm		:	id
			{
				$$.id=$1;
				$$.array=0;
			}
		|	id lparenSYM opt_commalist rparenSYM
			{
				$$.id=$1;
				$$.array=1;
			}
		;
		
id		:	numid
		|	stringidSYM
		;
				
numid		:	idSYM
		|	intidSYM
		;

opt_commalist	:	opt_commalist commaSYM
		|	/* epsilon */
		;

exp_list	:	exp_list commaSYM exp
			{
				$$=pars_explist_item($3,$1);
				}
		|	exp
			{
				$$=pars_explist_item($1,NULL);
			}
		;
		
optsimple_stat	:	simple_stat
			{
				/* simple_stat is already a heap-allocated ComalLine* */
				$$ = $1;
			}
		|	/* epsilon */
			{
				$$ = nullptr;
			}
		;

optof		:	ofSYM
		|	/* epsilon */
		;

optdo		:	doSYM
		|	/* epsilon */
		;

optthen		:	thenSYM
		|	/* epsilon */
		;
		
optread_only	:	read_onlySYM
			{
				$$=read_onlySYM;
			}
		|	/* epsilon */
			{
				$$=0;
			}
		;	

optclosed	:	closedSYM
			{
				$$=closedSYM;
			}
		|	/* epsilon */
			{
				$$=0;
			}
		;	

%%

PRIVATE void p_error(const char *s)
	{
		pars_error("%s", s);
		yyclearin;
	}
	

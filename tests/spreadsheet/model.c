#include "vsheet.h"
#include "vsformula.h"
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void set(struct vsheet *s, int r, int c, const char *src)
{
	assert(!vs_set_src(s, r, c, src));
}

static double number(struct vsheet *s, int r, int c)
{
	const struct vs_cell *cl = vs_get(s, r, c);
	assert(cl && cl->kind == VC_NUM);
	return cl->num;
}

/* Exercise the registry through the normal workbook parser and recalculation. */
static void functions(void)
{
	static const struct { const char *formula; double result; const char *text; } cases[] = {
		{ "ABS(-6)", 6 }, { "ACOS(1)", 0 }, { "ASIN(0)", 0 }, { "ATAN(1)", 0.7853981633974483 },
		{ "ATAN2(0,1)", 1.5707963267948966 }, { "CEILING(-6,-4)", -8 }, { "COS(0)", 1 },
		{ "DEGREES(PI())", 180 }, { "EXP(0)", 1 }, { "FACT(5)", 120 }, { "FLOOR(-6,-4)", -4 },
		{ "INT(-1.2)", -2 }, { "LN(EXP(2))", 2 }, { "LOG(8,2)", 3 }, { "LOG10(100)", 2 },
		{ "MOD(-3,2)", 1 }, { "PI()", 3.141592653589793 }, { "POWER(2,5)", 32 },
		{ "PRODUCT(A1:A4)", 400 }, { "QUOTIENT(-11,3)", -3 }, { "RADIANS(180)", 3.141592653589793 },
		{ "ROUND(1.005,2)", 1.01 }, { "ROUNDDOWN(-1.35,1)", -1.3 }, { "ROUNDUP(-1.31,1)", -1.4 },
		{ "SIGN(-8)", -1 }, { "SIN(PI()/2)", 1 }, { "SQRT(81)", 9 }, { "SUM( A4 : A1 ; 6 )", 30 },
		{ "SUMIF(B1:B4,\"a*\",A1:A4)", 22 }, { "SUMIFS(A1:A4,B1:B4,\"a*\",C1:C4,TRUE)", 2 },
		{ "SUMPRODUCT(A1:A4,D1:D4)", 154 }, { "SUMSQ(3,4)", 25 }, { "TAN(0)", 0 }, { "TRUNC(-1.7)", -1 },
		{ "ACOSH(1)", 0 }, { "ASINH(0)", 0 }, { "ATANH(0)", 0 }, { "COSH(0)", 1 },
		{ "SINH(0)", 0 }, { "TANH(0)", 0 }, { "EVEN(-2.1)", -4 }, { "ODD(0)", 1 }, { "MROUND(2.6,0.5)", 2.5 },
		{ "SQRTPI(PI())", 3.141592653589793 }, { "FACTDOUBLE(7)", 105 },
		{ "CEILING.MATH(-5,2,1)", -6 }, { "CEILING.PRECISE(-5,-2)", -4 },
		{ "FLOOR.MATH(-5,2,1)", -4 }, { "FLOOR.PRECISE(-5,-2)", -6 },
		{ "AVERAGE(A1:A4)", 6 }, { "AVERAGEIF(B1:B4,\"a*\",A1:A4)", 22.0 / 3 },
		{ "AVERAGEIFS(A1:A4,B1:B4,\"a*\",C1:C4,TRUE)", 2 }, { "COUNT(A1:C4)", 4 },
		{ "COUNTA(C1:C5)", 3 }, { "COUNTBLANK(C1:C5)", 3 },
		{ "COUNTIF(B1:B4,\"a~*\")", 1 }, { "COUNTIFS(B1:B4,\"A*\",A1:A4,\">2\")", 2 },
		{ "LARGE(A1:A4,2)", 10 }, { "MAX(A1:A4)", 10 }, { "MEDIAN(A1:A4)", 6 },
		{ "MIN(A1:A4)", 2 }, { "SMALL(A1:A4,2)", 2 },
		{ "STDEV.P(A1:A4)", 4 }, { "_xlfn.STDEV.S(2,4,6)", 2 }, { "STDEV(2,4,6)", 2 },
		{ "STDEVP(A1:A4)", 4 }, { "VAR.P(A1:A4)", 16 }, { "VAR.S(2,4,6)", 4 }, { "VAR(2,4,6)", 4 }, { "VARP(A1:A4)", 16 },
		{ "AVERAGEA(A1:C1)", 1 }, { "MAXA(C1:C4)", 1 }, { "MINA(C1:C4)", 0 },
		{ "MAXIFS(A1:A4,B1:B4,\"a*\")", 10 }, { "MINIFS(A1:A4,B1:B4,\"a*\")", 2 },
		{ "PERCENTILE(A1:A4,0.5)", 6 }, { "PERCENTILE.INC(A1:A4,0.5)", 6 },
		{ "PERCENTILE.EXC(A1:A4,0.4)", 2 }, { "QUARTILE(A1:A4,1)", 2 },
		{ "QUARTILE.INC(A1:A4,3)", 10 }, { "QUARTILE.EXC(A1:A4,2)", 6 },
		{ "AND(TRUE,2)", 1 }, { "FALSE()", 0 }, { "IF(FALSE,A0,6)", 6 },
		{ "IFERROR(A0, 11)", 11 }, { "IFNA(NA(), 3)", 3 }, { "IFS(FALSE,1,TRUE,2)", 2 },
		{ "NOT(TRUE)", 0 }, { "OR(FALSE,2)", 1 }, { "TRUE()", 1 }, { "XOR(TRUE,FALSE,TRUE)", 0 },
		{ "SWITCH(\"a\",\"A\",2,\"b\",3,4)", 2 }, { "CLEAN(\"abc\")", 0, "abc" },
		{ "CONCAT(B1:B2)", 0, "AlphaBeta" }, { "CONCATENATE(B1,\"!\")", 0, "Alpha!" },
		{ "EXACT(\"Abc\",\"abc\")", 0 }, { "FIND(\"ha\",B1)", 4 }, { "LEFT(\"éa\",1)", 0, "é" },
		{ "LEN(\"é€\")", 2 }, { "LOWER(B1)", 0, "alpha" }, { "MID(B1,2,3)", 0, "lph" },
		{ "REPT(\"ab\",2)", 0, "abab" }, { "RIGHT(B1,2)", 0, "ha" }, { "SEARCH(\"?H\",B1)", 3 },
		{ "SUBSTITUTE(\"xxyxx\",\"x\",\"a\",3)", 0, "xxyax" },
		{ "TEXTJOIN(\" / \",TRUE,B1:B2,C2:C3)", 0, "Alpha / Beta" },
		{ "TRIM(\"  a   b  \")", 0, "a b" }, { "UPPER(B1)", 0, "ALPHA" }, { "VALUE(\"12.5%\")", 0.125 },
		{ "COLUMN($D$2)", 4 }, { "COLUMNS(B1:D4)", 3 }, { "HLOOKUP(\"Beta\",B2:D4,3,FALSE)", 0, "a*" },
		{ "INDEX(B1:C4,2,1)", 0, "Beta" }, { "MATCH(\"B*t?\",B1:B4,0)", 2 },
		{ "ROW($A$3)", 3 }, { "ROWS(D1:D4)", 4 }, { "VLOOKUP(2,A1:B4,2,FALSE)", 0, "Alpha" },
		{ "XLOOKUP(2,A1:A4,B1:B4,\"missing\",0,-1)", 0, "Beta" },
		{ "CHOOSE(3,9,NA(),7)", 7 }, { "LOOKUP(6,A1:A4,D1:D4)", 6 }, { "XMATCH(6,A1:A4,1,2)", 3 },
		{ "DATE(2024,2,29)", 45351 }, { "DAY(60)", 29 }, { "DAYS(DATE(2024,3,1),DATE(2024,2,28))", 2 },
		{ "HOUR(TIME(3,21,6))", 3 }, { "MINUTE(TIME(3,21,6))", 21 }, { "MONTH(45351)", 2 },
		{ "NOW()>45000", 1 }, { "SECOND(TIME(3,21,6))", 6 }, { "TIME(12,0,0)", 0.5 },
		{ "TODAY()=INT(NOW())", 1 }, { "YEAR(45351)", 2024 },
		{ "EDATE(DATE(2024,1,31),1)", 45351 }, { "EOMONTH(DATE(2024,3,11),-1)", 45351 },
		{ "ISOWEEKNUM(DATE(2021,1,1))", 53 }, { "WEEKDAY(DATE(2024,2,29),2)", 4 },
		{ "WEEKNUM(DATE(2024,1,7),2)", 1 }, { "WEEKNUM(DATE(2024,1,7))", 2 },
		{ "ISBLANK(C2)", 1 }, { "ISERR(1/0)", 1 }, { "ISERROR(NA())", 1 }, { "ISLOGICAL(C1)", 1 },
		{ "ISNA(NA())", 1 }, { "ISNUMBER(TRUE)", 0 }, { "ISTEXT(B1)", 1 }, { "N(TRUE)", 1 },
		{ "NA()", 0, "#N/A" }, { "T(12)", 0, "" }, { "ISNONTEXT(C2)", 1 },
		{ "ISEVEN(-2.9)", 1 }, { "ISODD(-3.2)", 1 }, { "ISREF(A1:B4)", 1 }, { "TYPE(C1)", 4 },
		{ "ERROR.TYPE(1/0)", 2 }, { "FV(0,12,-10)", 120 }, { "NPV(0.1,110,121)", 200 },
		{ "PMT(0,10,1000)", -100 }, { "PV(0,10,-20)", 200 },
		{ "SLN(1000,200,10)", 80 }, { "RRI(2,100,121)", 0.1 }, { "PDURATION(0.1,100,121)", 2 },
		{ "SUM(2,3,4,5,6,7,8,9)", 44 }, { "IF(FALSE,NA(),2)", 2 },
		{ "XLOOKUP(3,A1:A4,B1:B4,\"missing\")", 0, "missing" },
		{ "XLOOKUP(6,A1:A4,B1:B4,,1)", 0, "Alpine" },
		{ "XLOOKUP(2,A1:A4,B1:B4,,1)", 0, "Alpha" },
		{ "XMATCH(6,A1:A4,-1,2)", 2 }, { "DATE(1900,2,29)", 60 }, { "DATE(1900,3,1)", 61 },
		{ "COLUMN()", 6 }, { "IFERROR(1)", 0, "#VALUE!" }, { "UNKNOWN_FN(2)", 0, "#NAME?" },
		{ "SUM(A0:A4)", 0, "#REF!" }, { "SUM(A1,2", 0, "#ERROR!" },
	};
	struct vsheet *s = vs_new();
	assert(s);
	set(s, 0, 0, "2"); set(s, 1, 0, "2"); set(s, 2, 0, "10"); set(s, 3, 0, "10");
	set(s, 0, 1, "Alpha"); set(s, 1, 1, "Beta"); set(s, 2, 1, "Alpine"); set(s, 3, 1, "a*");
	set(s, 0, 2, "TRUE"); set(s, 2, 2, "=\"\""); set(s, 3, 2, "FALSE");
	set(s, 0, 3, "11"); set(s, 1, 3, "6"); set(s, 2, 3, "5"); set(s, 3, 3, "7");
	size_t n = sizeof cases / sizeof cases[0];
	for (size_t i = 0; i < n; i++) {
		char input[180];
		snprintf(input, sizeof input, "=%s", cases[i].formula);
		set(s, (int)i, 5, input);
	}
	vs_recalc(s);
	for (size_t i = 0; i < n; i++) {
		const struct vs_cell *cell = vs_get(s, (int)i, 5);
		const char *expected = cases[i].text;
		int ok = expected ? (cell->kind == VC_TEXT || cell->kind == VC_ERR) && cell->str && !strcmp(cell->str, expected) :
		                    cell->kind == VC_NUM && fabs(cell->num - cases[i].result) < 1e-9;
		if (!ok) fprintf(stderr, "%s gave %s (%.15g), expected %s (%.15g)\n",
		                 cases[i].formula, cell->str ? cell->str : "", cell->num,
		                 expected ? expected : "", cases[i].result);
		assert(ok);
	}
	for (size_t i = 0; vs_function_at(i); i++) {
		const struct vs_function *fn = vs_function_at(i);
		char prefix[64];
		snprintf(prefix, sizeof prefix, "%s(", fn->name);
		size_t j = 0;
		for (; j < n; j++) {
			const char *name = cases[j].formula;
			if (!strncmp(name, "_xlfn.", 6)) name += 6;
			if (!strncmp(name, prefix, strlen(prefix))) break;
		}
		assert(j < n);
		assert(vs_function_find(fn->name) == fn && *vs_category_name(fn->category));
	}
	vs_free(s);
}

int main(void)
{
	functions();
	struct vs_range range;
	assert(vs_parse_range(" $c$6 : a2  ", &range));
	assert(range.r0 == 1 && range.r1 == 5 && range.c0 == 0 && range.c1 == 2);
	assert(vs_parse_range("ZZ10000", &range) && range.c1 == 701 && range.r1 == 9999);
	assert(!vs_parse_range("AAA1", &range) && !vs_parse_range("A0", &range));
	assert(!vs_parse_range("A1:B10001", &range) && !vs_parse_range("A1:B2,C3", &range));

	struct vsheet *s = vs_new();
	assert(s);
	set(s, 0, 0, "2");
	set(s, 1, 0, "4");
	set(s, 2, 0, "8");
	set(s, 0, 1, "=A1+$A$1");
	vs_get(s, 0, 1)->f.flags = VS_BOLD;
	set(s, 0, 2, "replace me");
	vs_get(s, 0, 2)->f.fill = 3;
	assert(vs_fill(s, (struct vs_range){ 0, 1, 2, 2 }, 0, NULL) == 4);
	assert(!strcmp(vs_get(s, 2, 1)->src, "=A3+$A$1") && vs_get(s, 2, 1)->f.flags == VS_BOLD);
	assert(vs_get(s, 2, 2)->f.fill == 3);
	assert(vs_fill(s, (struct vs_range){ 0, 1, 2, 2 }, 0, NULL) == 0);
	assert(vs_fill(s, (struct vs_range){ 0, 1, 2, 2 }, 1, (char[VS_ROWS]){ [1] = 1 }) == 2);
	assert(!strcmp(vs_get(s, 2, 2)->src, "=B3+$A$1"));
	assert(!strcmp(vs_get(s, 1, 2)->src, "replace me"));

	set(s, 0, 4, "=COUNTA(A1:C3)");
	set(s, 1, 4, "=IFERROR(1/0,42)");
	set(s, 2, 4, "=IFERROR(A1,42)+ABS(-3)");
	set(s, 3, 4, "=IFERROR(#REF!,2)");
	set(s, 4, 4, "=IFERROR(1)");
	vs_recalc(s);
	assert(number(s, 0, 4) == 9 && number(s, 1, 4) == 42 && number(s, 2, 4) == 5 && number(s, 3, 4) == 2);
	assert(vs_get(s, 4, 4)->kind == VC_ERR);
	assert(vs_sum_range(s, 3, 0, &range) && range.r0 == 0 && range.r1 == 2 && range.c1 == 0);
	assert(vs_sum_range(s, 0, 3, &range) && range.c0 == 0 && range.c1 == 2 && range.r1 == 0);
	assert(!vs_sum_range(s, 0, 0, &range));

	assert(vs_fill(s, (struct vs_range){ 0, 6, 400, 6 }, 0, NULL) == 0);
	assert(!vs_get(s, 400, 6));
	set(s, 0, 6, "value");
	assert(vs_fill(s, (struct vs_range){ 0, 6, 400, 6 }, 0, NULL) == 400);
	for (int r = 0; r <= 400; r++) assert(!strcmp(vs_get(s, r, 6)->src, "value"));
	assert(vs_fill(s, (struct vs_range){ 0, 0, VS_ROWS - 1, VS_COLS - 1 }, 0, NULL) == -1);

	char error[100];
	size_t len;
	char *saved = vs_save(s, &len);
	assert(saved && !vs_load(s, saved, len, error, sizeof error));
	free(saved);
	assert(number(s, 1, 4) == 42 && number(s, 2, 2) == 12);
	char *xlsx = vs_xlsx(s, &len);
	assert(xlsx && len > 22 && !memcmp(xlsx, "PK\3\4", 4));
	free(xlsx);
	vs_free(s);
	s = vs_new();
	assert(s);
	set(s, 8, 1, "March");
	set(s, 2, 3, "march budget");
	set(s, 2, 0, "=SUM(200,42)");
	vs_recalc(s);
	char hidden[VS_ROWS] = {0};
	assert(vs_find(s, "MARCH", 0, 0, 0, hidden) == vs_get(s, 2, 3));
	assert(vs_find(s, "march", 2, 3, 1, hidden) == vs_get(s, 8, 1));
	assert(vs_find(s, "march", 8, 1, 0, hidden) == vs_get(s, 2, 3));
	assert(vs_find(s, "sum(", 2, 0, 0, hidden) == vs_get(s, 2, 0));
	assert(vs_find(s, "242", 0, 0, 0, hidden) == vs_get(s, 2, 0));
	hidden[2] = 1;
	assert(vs_find(s, "march", 0, 0, 0, hidden) == vs_get(s, 8, 1));
	assert(!vs_find(s, "242", 0, 0, 0, hidden));
	assert(!vs_find(s, "", 0, 0, 0, hidden));
	vs_free(s);
	puts("Find in visible cells, formulas and calculated values passed");
	puts("Spreadsheet ranges, formula evaluation, fills, filter handling, and save/export passed");
	return 0;
}

/* html/html_parse.c — HTML parsing mode (#659, TODO.xslt-full/14).
 *
 * Tolerant HTML4/5 parse into the STANDARD DOM: same nodes, same
 * pool, same serializer as XML — no parallel tree (SSOT). Behaviors
 * follow libxml2's HTMLparser as Nokogiri exposes it: implied end
 * tags (p/li/td/tr/th/dt/dd/option/...), void elements, raw-text
 * script/style, minimized + unquoted attributes, case-insensitive
 * tag/attribute names, HTML named entities. With no explicit
 * <html>, the Nokogiri document shape is synthesized: <html><body>
 * (no <head> unless head content arrives; no implied <tbody>).
 *
 * The tokenizer never fails: malformed input degrades to text or
 * is dropped, and the builder closes open elements at EOF. */
#include "../leptris_internal.h"
#include "../dom/element.h"
#include "../dom/text.h"
#include "../dom/edges.h"
#include "../dom/comment.h"
#include "../dom/doctype.h"
#include "../dom/root_doc_map.h"
#include "../dom/diag.h"
#include "../dom/cdata.h"
#include "../dom/pi.h"
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdint.h>
#include <string.h>

/* HTML named character references, single-codepoint set
 * (generated from the WHATWG list; HTML4 252-set + common
 * punctuation). Names are matched case-SENSITIVELY. */
typedef struct { const char* name; uint32_t cp; } HtmlEnt;
/* WHATWG multi-codepoint entities (the main table is
 * single-codepoint; these expand to two). */
typedef struct { const char* name; uint32_t cp1, cp2; } HtmlEnt2;
static const HtmlEnt2 k_html_entities2[] = {
    {"NotEqualTilde", 0x2242, 0x0338},
    {"NotSubset",     0x2282, 0x20D2},
    {"ThickSpace",    0x205F, 0x200A},
    {"NotSuperset",   0x2283, 0x20D2},
    {"NotPrecedes",   0x227A, 0x20D2},
    {"NotSucceeds",   0x227B, 0x20D2},
    {"varsubsetneq",  0x228A, 0xFE00},
    {NULL, 0, 0}};
static int h_entity2_lookup(const char* name, size_t len,
                            uint32_t* cp1, uint32_t* cp2) {
    for (int i = 0; k_html_entities2[i].name; i++)
        if (strlen(k_html_entities2[i].name) == len &&
            strncmp(k_html_entities2[i].name, name, len) == 0) {
            *cp1 = k_html_entities2[i].cp1;
            *cp2 = k_html_entities2[i].cp2;
            return 1;
        }
    return 0;
}
static const HtmlEnt k_html_entities[] = {
    {"AElig", 0x000C6},
    {"AMP", 0x00026},
    {"Aacute", 0x000C1},
    {"Abreve", 0x00102},
    {"Acirc", 0x000C2},
    {"Acy", 0x00410},
    {"Afr", 0x1D504},
    {"Agrave", 0x000C0},
    {"Alpha", 0x00391},
    {"Amacr", 0x00100},
    {"And", 0x02A53},
    {"Aogon", 0x00104},
    {"Aopf", 0x1D538},
    {"ApplyFunction", 0x02061},
    {"Aring", 0x000C5},
    {"Ascr", 0x1D49C},
    {"Assign", 0x02254},
    {"Atilde", 0x000C3},
    {"Auml", 0x000C4},
    {"Backslash", 0x02216},
    {"Barv", 0x02AE7},
    {"Barwed", 0x02306},
    {"Bcy", 0x00411},
    {"Because", 0x02235},
    {"Bernoullis", 0x0212C},
    {"Beta", 0x00392},
    {"Bfr", 0x1D505},
    {"Bopf", 0x1D539},
    {"Breve", 0x002D8},
    {"Bscr", 0x0212C},
    {"Bumpeq", 0x0224E},
    {"CHcy", 0x00427},
    {"COPY", 0x000A9},
    {"Cacute", 0x00106},
    {"Cap", 0x022D2},
    {"CapitalDifferentialD", 0x02145},
    {"Cayleys", 0x0212D},
    {"Ccaron", 0x0010C},
    {"Ccedil", 0x000C7},
    {"Ccirc", 0x00108},
    {"Cconint", 0x02230},
    {"Cdot", 0x0010A},
    {"Cedilla", 0x000B8},
    {"CenterDot", 0x000B7},
    {"Cfr", 0x0212D},
    {"Chi", 0x003A7},
    {"CircleDot", 0x02299},
    {"CircleMinus", 0x02296},
    {"CirclePlus", 0x02295},
    {"CircleTimes", 0x02297},
    {"ClockwiseContourIntegral", 0x02232},
    {"CloseCurlyDoubleQuote", 0x0201D},
    {"CloseCurlyQuote", 0x02019},
    {"Colon", 0x02237},
    {"Colone", 0x02A74},
    {"Congruent", 0x02261},
    {"Conint", 0x0222F},
    {"ContourIntegral", 0x0222E},
    {"Copf", 0x02102},
    {"Coproduct", 0x02210},
    {"CounterClockwiseContourIntegral", 0x02233},
    {"Cross", 0x02A2F},
    {"Cscr", 0x1D49E},
    {"Cup", 0x022D3},
    {"CupCap", 0x0224D},
    {"DD", 0x02145},
    {"DDotrahd", 0x02911},
    {"DJcy", 0x00402},
    {"DScy", 0x00405},
    {"DZcy", 0x0040F},
    {"Dagger", 0x02021},
    {"Darr", 0x021A1},
    {"Dashv", 0x02AE4},
    {"Dcaron", 0x0010E},
    {"Dcy", 0x00414},
    {"Del", 0x02207},
    {"Delta", 0x00394},
    {"Dfr", 0x1D507},
    {"DiacriticalAcute", 0x000B4},
    {"DiacriticalDot", 0x002D9},
    {"DiacriticalDoubleAcute", 0x002DD},
    {"DiacriticalGrave", 0x00060},
    {"DiacriticalTilde", 0x002DC},
    {"Diamond", 0x022C4},
    {"DifferentialD", 0x02146},
    {"Dopf", 0x1D53B},
    {"Dot", 0x000A8},
    {"DotDot", 0x020DC},
    {"DotEqual", 0x02250},
    {"DoubleContourIntegral", 0x0222F},
    {"DoubleDot", 0x000A8},
    {"DoubleDownArrow", 0x021D3},
    {"DoubleLeftArrow", 0x021D0},
    {"DoubleLeftRightArrow", 0x021D4},
    {"DoubleLeftTee", 0x02AE4},
    {"DoubleLongLeftArrow", 0x027F8},
    {"DoubleLongLeftRightArrow", 0x027FA},
    {"DoubleLongRightArrow", 0x027F9},
    {"DoubleRightArrow", 0x021D2},
    {"DoubleRightTee", 0x022A8},
    {"DoubleUpArrow", 0x021D1},
    {"DoubleUpDownArrow", 0x021D5},
    {"DoubleVerticalBar", 0x02225},
    {"DownArrow", 0x02193},
    {"DownArrowBar", 0x02913},
    {"DownArrowUpArrow", 0x021F5},
    {"DownBreve", 0x00311},
    {"DownLeftRightVector", 0x02950},
    {"DownLeftTeeVector", 0x0295E},
    {"DownLeftVector", 0x021BD},
    {"DownLeftVectorBar", 0x02956},
    {"DownRightTeeVector", 0x0295F},
    {"DownRightVector", 0x021C1},
    {"DownRightVectorBar", 0x02957},
    {"DownTee", 0x022A4},
    {"DownTeeArrow", 0x021A7},
    {"Downarrow", 0x021D3},
    {"Dscr", 0x1D49F},
    {"Dstrok", 0x00110},
    {"ENG", 0x0014A},
    {"ETH", 0x000D0},
    {"Eacute", 0x000C9},
    {"Ecaron", 0x0011A},
    {"Ecirc", 0x000CA},
    {"Ecy", 0x0042D},
    {"Edot", 0x00116},
    {"Efr", 0x1D508},
    {"Egrave", 0x000C8},
    {"Element", 0x02208},
    {"Emacr", 0x00112},
    {"EmptySmallSquare", 0x025FB},
    {"EmptyVerySmallSquare", 0x025AB},
    {"Eogon", 0x00118},
    {"Eopf", 0x1D53C},
    {"Epsilon", 0x00395},
    {"Equal", 0x02A75},
    {"EqualTilde", 0x02242},
    {"Equilibrium", 0x021CC},
    {"Escr", 0x02130},
    {"Esim", 0x02A73},
    {"Eta", 0x00397},
    {"Euml", 0x000CB},
    {"Exists", 0x02203},
    {"ExponentialE", 0x02147},
    {"Fcy", 0x00424},
    {"Ffr", 0x1D509},
    {"FilledSmallSquare", 0x025FC},
    {"FilledVerySmallSquare", 0x025AA},
    {"Fopf", 0x1D53D},
    {"ForAll", 0x02200},
    {"Fouriertrf", 0x02131},
    {"Fscr", 0x02131},
    {"GJcy", 0x00403},
    {"GT", 0x0003E},
    {"Gamma", 0x00393},
    {"Gammad", 0x003DC},
    {"Gbreve", 0x0011E},
    {"Gcedil", 0x00122},
    {"Gcirc", 0x0011C},
    {"Gcy", 0x00413},
    {"Gdot", 0x00120},
    {"Gfr", 0x1D50A},
    {"Gg", 0x022D9},
    {"Gopf", 0x1D53E},
    {"GreaterEqual", 0x02265},
    {"GreaterEqualLess", 0x022DB},
    {"GreaterFullEqual", 0x02267},
    {"GreaterGreater", 0x02AA2},
    {"GreaterLess", 0x02277},
    {"GreaterSlantEqual", 0x02A7E},
    {"GreaterTilde", 0x02273},
    {"Gscr", 0x1D4A2},
    {"Gt", 0x0226B},
    {"HARDcy", 0x0042A},
    {"Hacek", 0x002C7},
    {"Hat", 0x0005E},
    {"Hcirc", 0x00124},
    {"Hfr", 0x0210C},
    {"HilbertSpace", 0x0210B},
    {"Hopf", 0x0210D},
    {"HorizontalLine", 0x02500},
    {"Hscr", 0x0210B},
    {"Hstrok", 0x00126},
    {"HumpDownHump", 0x0224E},
    {"HumpEqual", 0x0224F},
    {"IEcy", 0x00415},
    {"IJlig", 0x00132},
    {"IOcy", 0x00401},
    {"Iacute", 0x000CD},
    {"Icirc", 0x000CE},
    {"Icy", 0x00418},
    {"Idot", 0x00130},
    {"Ifr", 0x02111},
    {"Igrave", 0x000CC},
    {"Im", 0x02111},
    {"Imacr", 0x0012A},
    {"ImaginaryI", 0x02148},
    {"Implies", 0x021D2},
    {"Int", 0x0222C},
    {"Integral", 0x0222B},
    {"Intersection", 0x022C2},
    {"InvisibleComma", 0x02063},
    {"InvisibleTimes", 0x02062},
    {"Iogon", 0x0012E},
    {"Iopf", 0x1D540},
    {"Iota", 0x00399},
    {"Iscr", 0x02110},
    {"Itilde", 0x00128},
    {"Iukcy", 0x00406},
    {"Iuml", 0x000CF},
    {"Jcirc", 0x00134},
    {"Jcy", 0x00419},
    {"Jfr", 0x1D50D},
    {"Jopf", 0x1D541},
    {"Jscr", 0x1D4A5},
    {"Jsercy", 0x00408},
    {"Jukcy", 0x00404},
    {"KHcy", 0x00425},
    {"KJcy", 0x0040C},
    {"Kappa", 0x0039A},
    {"Kcedil", 0x00136},
    {"Kcy", 0x0041A},
    {"Kfr", 0x1D50E},
    {"Kopf", 0x1D542},
    {"Kscr", 0x1D4A6},
    {"LJcy", 0x00409},
    {"LT", 0x0003C},
    {"Lacute", 0x00139},
    {"Lambda", 0x0039B},
    {"Lang", 0x027EA},
    {"Laplacetrf", 0x02112},
    {"Larr", 0x0219E},
    {"Lcaron", 0x0013D},
    {"Lcedil", 0x0013B},
    {"Lcy", 0x0041B},
    {"LeftAngleBracket", 0x027E8},
    {"LeftArrow", 0x02190},
    {"LeftArrowBar", 0x021E4},
    {"LeftArrowRightArrow", 0x021C6},
    {"LeftCeiling", 0x02308},
    {"LeftDoubleBracket", 0x027E6},
    {"LeftDownTeeVector", 0x02961},
    {"LeftDownVector", 0x021C3},
    {"LeftDownVectorBar", 0x02959},
    {"LeftFloor", 0x0230A},
    {"LeftRightArrow", 0x02194},
    {"LeftRightVector", 0x0294E},
    {"LeftTee", 0x022A3},
    {"LeftTeeArrow", 0x021A4},
    {"LeftTeeVector", 0x0295A},
    {"LeftTriangle", 0x022B2},
    {"LeftTriangleBar", 0x029CF},
    {"LeftTriangleEqual", 0x022B4},
    {"LeftUpDownVector", 0x02951},
    {"LeftUpTeeVector", 0x02960},
    {"LeftUpVector", 0x021BF},
    {"LeftUpVectorBar", 0x02958},
    {"LeftVector", 0x021BC},
    {"LeftVectorBar", 0x02952},
    {"Leftarrow", 0x021D0},
    {"Leftrightarrow", 0x021D4},
    {"LessEqualGreater", 0x022DA},
    {"LessFullEqual", 0x02266},
    {"LessGreater", 0x02276},
    {"LessLess", 0x02AA1},
    {"LessSlantEqual", 0x02A7D},
    {"LessTilde", 0x02272},
    {"Lfr", 0x1D50F},
    {"Ll", 0x022D8},
    {"Lleftarrow", 0x021DA},
    {"Lmidot", 0x0013F},
    {"LongLeftArrow", 0x027F5},
    {"LongLeftRightArrow", 0x027F7},
    {"LongRightArrow", 0x027F6},
    {"Longleftarrow", 0x027F8},
    {"Longleftrightarrow", 0x027FA},
    {"Longrightarrow", 0x027F9},
    {"Lopf", 0x1D543},
    {"LowerLeftArrow", 0x02199},
    {"LowerRightArrow", 0x02198},
    {"Lscr", 0x02112},
    {"Lsh", 0x021B0},
    {"Lstrok", 0x00141},
    {"Lt", 0x0226A},
    {"Map", 0x02905},
    {"Mcy", 0x0041C},
    {"MediumSpace", 0x0205F},
    {"Mellintrf", 0x02133},
    {"Mfr", 0x1D510},
    {"MinusPlus", 0x02213},
    {"Mopf", 0x1D544},
    {"Mscr", 0x02133},
    {"Mu", 0x0039C},
    {"NJcy", 0x0040A},
    {"Nacute", 0x00143},
    {"Ncaron", 0x00147},
    {"Ncedil", 0x00145},
    {"Ncy", 0x0041D},
    {"NegativeMediumSpace", 0x0200B},
    {"NegativeThickSpace", 0x0200B},
    {"NegativeThinSpace", 0x0200B},
    {"NegativeVeryThinSpace", 0x0200B},
    {"NestedGreaterGreater", 0x0226B},
    {"NestedLessLess", 0x0226A},
    {"NewLine", 0x0000A},
    {"Nfr", 0x1D511},
    {"NoBreak", 0x02060},
    {"NonBreakingSpace", 0x000A0},
    {"Nopf", 0x02115},
    {"Not", 0x02AEC},
    {"NotCongruent", 0x02262},
    {"NotCupCap", 0x0226D},
    {"NotDoubleVerticalBar", 0x02226},
    {"NotElement", 0x02209},
    {"NotEqual", 0x02260},
    {"NotExists", 0x02204},
    {"NotGreater", 0x0226F},
    {"NotGreaterEqual", 0x02271},
    {"NotGreaterLess", 0x02279},
    {"NotGreaterTilde", 0x02275},
    {"NotLeftTriangle", 0x022EA},
    {"NotLeftTriangleEqual", 0x022EC},
    {"NotLess", 0x0226E},
    {"NotLessEqual", 0x02270},
    {"NotLessGreater", 0x02278},
    {"NotLessTilde", 0x02274},
    {"NotPrecedes", 0x02280},
    {"NotPrecedesSlantEqual", 0x022E0},
    {"NotReverseElement", 0x0220C},
    {"NotRightTriangle", 0x022EB},
    {"NotRightTriangleEqual", 0x022ED},
    {"NotSquareSubsetEqual", 0x022E2},
    {"NotSquareSupersetEqual", 0x022E3},
    {"NotSubsetEqual", 0x02288},
    {"NotSucceeds", 0x02281},
    {"NotSucceedsSlantEqual", 0x022E1},
    {"NotSupersetEqual", 0x02289},
    {"NotTilde", 0x02241},
    {"NotTildeEqual", 0x02244},
    {"NotTildeFullEqual", 0x02247},
    {"NotTildeTilde", 0x02249},
    {"NotVerticalBar", 0x02224},
    {"Nscr", 0x1D4A9},
    {"Ntilde", 0x000D1},
    {"Nu", 0x0039D},
    {"OElig", 0x00152},
    {"Oacute", 0x000D3},
    {"Ocirc", 0x000D4},
    {"Ocy", 0x0041E},
    {"Odblac", 0x00150},
    {"Ofr", 0x1D512},
    {"Ograve", 0x000D2},
    {"Omacr", 0x0014C},
    {"Omega", 0x003A9},
    {"Omicron", 0x0039F},
    {"Oopf", 0x1D546},
    {"OpenCurlyDoubleQuote", 0x0201C},
    {"OpenCurlyQuote", 0x02018},
    {"Or", 0x02A54},
    {"Oscr", 0x1D4AA},
    {"Oslash", 0x000D8},
    {"Otilde", 0x000D5},
    {"Otimes", 0x02A37},
    {"Ouml", 0x000D6},
    {"OverBar", 0x0203E},
    {"OverBrace", 0x023DE},
    {"OverBracket", 0x023B4},
    {"OverParenthesis", 0x023DC},
    {"PartialD", 0x02202},
    {"Pcy", 0x0041F},
    {"Pfr", 0x1D513},
    {"Phi", 0x003A6},
    {"Pi", 0x003A0},
    {"PlusMinus", 0x000B1},
    {"Poincareplane", 0x0210C},
    {"Popf", 0x02119},
    {"Pr", 0x02ABB},
    {"Precedes", 0x0227A},
    {"PrecedesEqual", 0x02AAF},
    {"PrecedesSlantEqual", 0x0227C},
    {"PrecedesTilde", 0x0227E},
    {"Prime", 0x02033},
    {"Product", 0x0220F},
    {"Proportion", 0x02237},
    {"Proportional", 0x0221D},
    {"Pscr", 0x1D4AB},
    {"Psi", 0x003A8},
    {"QUOT", 0x00022},
    {"Qfr", 0x1D514},
    {"Qopf", 0x0211A},
    {"Qscr", 0x1D4AC},
    {"RBarr", 0x02910},
    {"REG", 0x000AE},
    {"Racute", 0x00154},
    {"Rang", 0x027EB},
    {"Rarr", 0x021A0},
    {"Rarrtl", 0x02916},
    {"Rcaron", 0x00158},
    {"Rcedil", 0x00156},
    {"Rcy", 0x00420},
    {"Re", 0x0211C},
    {"ReverseElement", 0x0220B},
    {"ReverseEquilibrium", 0x021CB},
    {"ReverseUpEquilibrium", 0x0296F},
    {"Rfr", 0x0211C},
    {"Rho", 0x003A1},
    {"RightAngleBracket", 0x027E9},
    {"RightArrow", 0x02192},
    {"RightArrowBar", 0x021E5},
    {"RightArrowLeftArrow", 0x021C4},
    {"RightCeiling", 0x02309},
    {"RightDoubleBracket", 0x027E7},
    {"RightDownTeeVector", 0x0295D},
    {"RightDownVector", 0x021C2},
    {"RightDownVectorBar", 0x02955},
    {"RightFloor", 0x0230B},
    {"RightTee", 0x022A2},
    {"RightTeeArrow", 0x021A6},
    {"RightTeeVector", 0x0295B},
    {"RightTriangle", 0x022B3},
    {"RightTriangleBar", 0x029D0},
    {"RightTriangleEqual", 0x022B5},
    {"RightUpDownVector", 0x0294F},
    {"RightUpTeeVector", 0x0295C},
    {"RightUpVector", 0x021BE},
    {"RightUpVectorBar", 0x02954},
    {"RightVector", 0x021C0},
    {"RightVectorBar", 0x02953},
    {"Rightarrow", 0x021D2},
    {"Ropf", 0x0211D},
    {"RoundImplies", 0x02970},
    {"Rrightarrow", 0x021DB},
    {"Rscr", 0x0211B},
    {"Rsh", 0x021B1},
    {"RuleDelayed", 0x029F4},
    {"SHCHcy", 0x00429},
    {"SHcy", 0x00428},
    {"SOFTcy", 0x0042C},
    {"Sacute", 0x0015A},
    {"Sc", 0x02ABC},
    {"Scaron", 0x00160},
    {"Scedil", 0x0015E},
    {"Scirc", 0x0015C},
    {"Scy", 0x00421},
    {"Sfr", 0x1D516},
    {"ShortDownArrow", 0x02193},
    {"ShortLeftArrow", 0x02190},
    {"ShortRightArrow", 0x02192},
    {"ShortUpArrow", 0x02191},
    {"Sigma", 0x003A3},
    {"SmallCircle", 0x02218},
    {"Sopf", 0x1D54A},
    {"Sqrt", 0x0221A},
    {"Square", 0x025A1},
    {"SquareIntersection", 0x02293},
    {"SquareSubset", 0x0228F},
    {"SquareSubsetEqual", 0x02291},
    {"SquareSuperset", 0x02290},
    {"SquareSupersetEqual", 0x02292},
    {"SquareUnion", 0x02294},
    {"Sscr", 0x1D4AE},
    {"Star", 0x022C6},
    {"Sub", 0x022D0},
    {"Subset", 0x022D0},
    {"SubsetEqual", 0x02286},
    {"Succeeds", 0x0227B},
    {"SucceedsEqual", 0x02AB0},
    {"SucceedsSlantEqual", 0x0227D},
    {"SucceedsTilde", 0x0227F},
    {"SuchThat", 0x0220B},
    {"Sum", 0x02211},
    {"Sup", 0x022D1},
    {"Superset", 0x02283},
    {"SupersetEqual", 0x02287},
    {"Supset", 0x022D1},
    {"THORN", 0x000DE},
    {"TRADE", 0x02122},
    {"TSHcy", 0x0040B},
    {"TScy", 0x00426},
    {"Tab", 0x00009},
    {"Tau", 0x003A4},
    {"Tcaron", 0x00164},
    {"Tcedil", 0x00162},
    {"Tcy", 0x00422},
    {"Tfr", 0x1D517},
    {"Therefore", 0x02234},
    {"Theta", 0x00398},
    {"ThinSpace", 0x02009},
    {"Tilde", 0x0223C},
    {"TildeEqual", 0x02243},
    {"TildeFullEqual", 0x02245},
    {"TildeTilde", 0x02248},
    {"Topf", 0x1D54B},
    {"TripleDot", 0x020DB},
    {"Tscr", 0x1D4AF},
    {"Tstrok", 0x00166},
    {"Uacute", 0x000DA},
    {"Uarr", 0x0219F},
    {"Uarrocir", 0x02949},
    {"Ubrcy", 0x0040E},
    {"Ubreve", 0x0016C},
    {"Ucirc", 0x000DB},
    {"Ucy", 0x00423},
    {"Udblac", 0x00170},
    {"Ufr", 0x1D518},
    {"Ugrave", 0x000D9},
    {"Umacr", 0x0016A},
    {"UnderBar", 0x0005F},
    {"UnderBrace", 0x023DF},
    {"UnderBracket", 0x023B5},
    {"UnderParenthesis", 0x023DD},
    {"Union", 0x022C3},
    {"UnionPlus", 0x0228E},
    {"Uogon", 0x00172},
    {"Uopf", 0x1D54C},
    {"UpArrow", 0x02191},
    {"UpArrowBar", 0x02912},
    {"UpArrowDownArrow", 0x021C5},
    {"UpDownArrow", 0x02195},
    {"UpEquilibrium", 0x0296E},
    {"UpTee", 0x022A5},
    {"UpTeeArrow", 0x021A5},
    {"Uparrow", 0x021D1},
    {"Updownarrow", 0x021D5},
    {"UpperLeftArrow", 0x02196},
    {"UpperRightArrow", 0x02197},
    {"Upsi", 0x003D2},
    {"Upsilon", 0x003A5},
    {"Uring", 0x0016E},
    {"Uscr", 0x1D4B0},
    {"Utilde", 0x00168},
    {"Uuml", 0x000DC},
    {"VDash", 0x022AB},
    {"Vbar", 0x02AEB},
    {"Vcy", 0x00412},
    {"Vdash", 0x022A9},
    {"Vdashl", 0x02AE6},
    {"Vee", 0x022C1},
    {"Verbar", 0x02016},
    {"Vert", 0x02016},
    {"VerticalBar", 0x02223},
    {"VerticalLine", 0x0007C},
    {"VerticalSeparator", 0x02758},
    {"VerticalTilde", 0x02240},
    {"VeryThinSpace", 0x0200A},
    {"Vfr", 0x1D519},
    {"Vopf", 0x1D54D},
    {"Vscr", 0x1D4B1},
    {"Vvdash", 0x022AA},
    {"Wcirc", 0x00174},
    {"Wedge", 0x022C0},
    {"Wfr", 0x1D51A},
    {"Wopf", 0x1D54E},
    {"Wscr", 0x1D4B2},
    {"Xfr", 0x1D51B},
    {"Xi", 0x0039E},
    {"Xopf", 0x1D54F},
    {"Xscr", 0x1D4B3},
    {"YAcy", 0x0042F},
    {"YIcy", 0x00407},
    {"YUcy", 0x0042E},
    {"Yacute", 0x000DD},
    {"Ycirc", 0x00176},
    {"Ycy", 0x0042B},
    {"Yfr", 0x1D51C},
    {"Yopf", 0x1D550},
    {"Yscr", 0x1D4B4},
    {"Yuml", 0x00178},
    {"ZHcy", 0x00416},
    {"Zacute", 0x00179},
    {"Zcaron", 0x0017D},
    {"Zcy", 0x00417},
    {"Zdot", 0x0017B},
    {"ZeroWidthSpace", 0x0200B},
    {"Zeta", 0x00396},
    {"Zfr", 0x02128},
    {"Zopf", 0x02124},
    {"Zscr", 0x1D4B5},
    {"aacute", 0x000E1},
    {"abreve", 0x00103},
    {"ac", 0x0223E},
    {"acd", 0x0223F},
    {"acirc", 0x000E2},
    {"acute", 0x000B4},
    {"acy", 0x00430},
    {"aelig", 0x000E6},
    {"af", 0x02061},
    {"afr", 0x1D51E},
    {"agrave", 0x000E0},
    {"alefsym", 0x02135},
    {"aleph", 0x02135},
    {"alpha", 0x003B1},
    {"amacr", 0x00101},
    {"amalg", 0x02A3F},
    {"amp", 0x00026},
    {"and", 0x02227},
    {"andand", 0x02A55},
    {"andd", 0x02A5C},
    {"andslope", 0x02A58},
    {"andv", 0x02A5A},
    {"ang", 0x02220},
    {"ange", 0x029A4},
    {"angle", 0x02220},
    {"angmsd", 0x02221},
    {"angmsdaa", 0x029A8},
    {"angmsdab", 0x029A9},
    {"angmsdac", 0x029AA},
    {"angmsdad", 0x029AB},
    {"angmsdae", 0x029AC},
    {"angmsdaf", 0x029AD},
    {"angmsdag", 0x029AE},
    {"angmsdah", 0x029AF},
    {"angrt", 0x0221F},
    {"angrtvb", 0x022BE},
    {"angrtvbd", 0x0299D},
    {"angsph", 0x02222},
    {"angst", 0x000C5},
    {"angzarr", 0x0237C},
    {"aogon", 0x00105},
    {"aopf", 0x1D552},
    {"ap", 0x02248},
    {"apE", 0x02A70},
    {"apacir", 0x02A6F},
    {"ape", 0x0224A},
    {"apid", 0x0224B},
    {"apos", 0x00027},
    {"approx", 0x02248},
    {"approxeq", 0x0224A},
    {"aring", 0x000E5},
    {"ascr", 0x1D4B6},
    {"ast", 0x0002A},
    {"asymp", 0x02248},
    {"asympeq", 0x0224D},
    {"atilde", 0x000E3},
    {"auml", 0x000E4},
    {"awconint", 0x02233},
    {"awint", 0x02A11},
    {"bNot", 0x02AED},
    {"backcong", 0x0224C},
    {"backepsilon", 0x003F6},
    {"backprime", 0x02035},
    {"backsim", 0x0223D},
    {"backsimeq", 0x022CD},
    {"barvee", 0x022BD},
    {"barwed", 0x02305},
    {"barwedge", 0x02305},
    {"bbrk", 0x023B5},
    {"bbrktbrk", 0x023B6},
    {"bcong", 0x0224C},
    {"bcy", 0x00431},
    {"bdquo", 0x0201E},
    {"becaus", 0x02235},
    {"because", 0x02235},
    {"bemptyv", 0x029B0},
    {"bepsi", 0x003F6},
    {"bernou", 0x0212C},
    {"beta", 0x003B2},
    {"beth", 0x02136},
    {"between", 0x0226C},
    {"bfr", 0x1D51F},
    {"bigcap", 0x022C2},
    {"bigcirc", 0x025EF},
    {"bigcup", 0x022C3},
    {"bigodot", 0x02A00},
    {"bigoplus", 0x02A01},
    {"bigotimes", 0x02A02},
    {"bigsqcup", 0x02A06},
    {"bigstar", 0x02605},
    {"bigtriangledown", 0x025BD},
    {"bigtriangleup", 0x025B3},
    {"biguplus", 0x02A04},
    {"bigvee", 0x022C1},
    {"bigwedge", 0x022C0},
    {"bkarow", 0x0290D},
    {"blacklozenge", 0x029EB},
    {"blacksquare", 0x025AA},
    {"blacktriangle", 0x025B4},
    {"blacktriangledown", 0x025BE},
    {"blacktriangleleft", 0x025C2},
    {"blacktriangleright", 0x025B8},
    {"blank", 0x02423},
    {"blk12", 0x02592},
    {"blk14", 0x02591},
    {"blk34", 0x02593},
    {"block", 0x02588},
    {"bnot", 0x02310},
    {"bopf", 0x1D553},
    {"bot", 0x022A5},
    {"bottom", 0x022A5},
    {"bowtie", 0x022C8},
    {"boxDL", 0x02557},
    {"boxDR", 0x02554},
    {"boxDl", 0x02556},
    {"boxDr", 0x02553},
    {"boxH", 0x02550},
    {"boxHD", 0x02566},
    {"boxHU", 0x02569},
    {"boxHd", 0x02564},
    {"boxHu", 0x02567},
    {"boxUL", 0x0255D},
    {"boxUR", 0x0255A},
    {"boxUl", 0x0255C},
    {"boxUr", 0x02559},
    {"boxV", 0x02551},
    {"boxVH", 0x0256C},
    {"boxVL", 0x02563},
    {"boxVR", 0x02560},
    {"boxVh", 0x0256B},
    {"boxVl", 0x02562},
    {"boxVr", 0x0255F},
    {"boxbox", 0x029C9},
    {"boxdL", 0x02555},
    {"boxdR", 0x02552},
    {"boxdl", 0x02510},
    {"boxdr", 0x0250C},
    {"boxh", 0x02500},
    {"boxhD", 0x02565},
    {"boxhU", 0x02568},
    {"boxhd", 0x0252C},
    {"boxhu", 0x02534},
    {"boxminus", 0x0229F},
    {"boxplus", 0x0229E},
    {"boxtimes", 0x022A0},
    {"boxuL", 0x0255B},
    {"boxuR", 0x02558},
    {"boxul", 0x02518},
    {"boxur", 0x02514},
    {"boxv", 0x02502},
    {"boxvH", 0x0256A},
    {"boxvL", 0x02561},
    {"boxvR", 0x0255E},
    {"boxvh", 0x0253C},
    {"boxvl", 0x02524},
    {"boxvr", 0x0251C},
    {"bprime", 0x02035},
    {"breve", 0x002D8},
    {"brvbar", 0x000A6},
    {"bscr", 0x1D4B7},
    {"bsemi", 0x0204F},
    {"bsim", 0x0223D},
    {"bsime", 0x022CD},
    {"bsol", 0x0005C},
    {"bsolb", 0x029C5},
    {"bsolhsub", 0x027C8},
    {"bull", 0x02022},
    {"bullet", 0x02022},
    {"bump", 0x0224E},
    {"bumpE", 0x02AAE},
    {"bumpe", 0x0224F},
    {"bumpeq", 0x0224F},
    {"cacute", 0x00107},
    {"cap", 0x02229},
    {"capand", 0x02A44},
    {"capbrcup", 0x02A49},
    {"capcap", 0x02A4B},
    {"capcup", 0x02A47},
    {"capdot", 0x02A40},
    {"caret", 0x02041},
    {"caron", 0x002C7},
    {"ccaps", 0x02A4D},
    {"ccaron", 0x0010D},
    {"ccedil", 0x000E7},
    {"ccirc", 0x00109},
    {"ccups", 0x02A4C},
    {"ccupssm", 0x02A50},
    {"cdot", 0x0010B},
    {"cedil", 0x000B8},
    {"cemptyv", 0x029B2},
    {"cent", 0x000A2},
    {"centerdot", 0x000B7},
    {"cfr", 0x1D520},
    {"chcy", 0x00447},
    {"check", 0x02713},
    {"checkmark", 0x02713},
    {"chi", 0x003C7},
    {"cir", 0x025CB},
    {"cirE", 0x029C3},
    {"circ", 0x002C6},
    {"circeq", 0x02257},
    {"circlearrowleft", 0x021BA},
    {"circlearrowright", 0x021BB},
    {"circledR", 0x000AE},
    {"circledS", 0x024C8},
    {"circledast", 0x0229B},
    {"circledcirc", 0x0229A},
    {"circleddash", 0x0229D},
    {"cire", 0x02257},
    {"cirfnint", 0x02A10},
    {"cirmid", 0x02AEF},
    {"cirscir", 0x029C2},
    {"clubs", 0x02663},
    {"clubsuit", 0x02663},
    {"colon", 0x0003A},
    {"colone", 0x02254},
    {"coloneq", 0x02254},
    {"comma", 0x0002C},
    {"commat", 0x00040},
    {"comp", 0x02201},
    {"compfn", 0x02218},
    {"complement", 0x02201},
    {"complexes", 0x02102},
    {"cong", 0x02245},
    {"congdot", 0x02A6D},
    {"conint", 0x0222E},
    {"copf", 0x1D554},
    {"coprod", 0x02210},
    {"copy", 0x000A9},
    {"copysr", 0x02117},
    {"crarr", 0x021B5},
    {"cross", 0x02717},
    {"cscr", 0x1D4B8},
    {"csub", 0x02ACF},
    {"csube", 0x02AD1},
    {"csup", 0x02AD0},
    {"csupe", 0x02AD2},
    {"ctdot", 0x022EF},
    {"cudarrl", 0x02938},
    {"cudarrr", 0x02935},
    {"cuepr", 0x022DE},
    {"cuesc", 0x022DF},
    {"cularr", 0x021B6},
    {"cularrp", 0x0293D},
    {"cup", 0x0222A},
    {"cupbrcap", 0x02A48},
    {"cupcap", 0x02A46},
    {"cupcup", 0x02A4A},
    {"cupdot", 0x0228D},
    {"cupor", 0x02A45},
    {"curarr", 0x021B7},
    {"curarrm", 0x0293C},
    {"curlyeqprec", 0x022DE},
    {"curlyeqsucc", 0x022DF},
    {"curlyvee", 0x022CE},
    {"curlywedge", 0x022CF},
    {"curren", 0x000A4},
    {"curvearrowleft", 0x021B6},
    {"curvearrowright", 0x021B7},
    {"cuvee", 0x022CE},
    {"cuwed", 0x022CF},
    {"cwconint", 0x02232},
    {"cwint", 0x02231},
    {"cylcty", 0x0232D},
    {"dArr", 0x021D3},
    {"dHar", 0x02965},
    {"dagger", 0x02020},
    {"daleth", 0x02138},
    {"darr", 0x02193},
    {"dash", 0x02010},
    {"dashv", 0x022A3},
    {"dbkarow", 0x0290F},
    {"dblac", 0x002DD},
    {"dcaron", 0x0010F},
    {"dcy", 0x00434},
    {"dd", 0x02146},
    {"ddagger", 0x02021},
    {"ddarr", 0x021CA},
    {"ddotseq", 0x02A77},
    {"deg", 0x000B0},
    {"delta", 0x003B4},
    {"demptyv", 0x029B1},
    {"dfisht", 0x0297F},
    {"dfr", 0x1D521},
    {"dharl", 0x021C3},
    {"dharr", 0x021C2},
    {"diam", 0x022C4},
    {"diamond", 0x022C4},
    {"diamondsuit", 0x02666},
    {"diams", 0x02666},
    {"die", 0x000A8},
    {"digamma", 0x003DD},
    {"disin", 0x022F2},
    {"div", 0x000F7},
    {"divide", 0x000F7},
    {"divideontimes", 0x022C7},
    {"divonx", 0x022C7},
    {"djcy", 0x00452},
    {"dlcorn", 0x0231E},
    {"dlcrop", 0x0230D},
    {"dollar", 0x00024},
    {"dopf", 0x1D555},
    {"dot", 0x002D9},
    {"doteq", 0x02250},
    {"doteqdot", 0x02251},
    {"dotminus", 0x02238},
    {"dotplus", 0x02214},
    {"dotsquare", 0x022A1},
    {"doublebarwedge", 0x02306},
    {"downarrow", 0x02193},
    {"downdownarrows", 0x021CA},
    {"downharpoonleft", 0x021C3},
    {"downharpoonright", 0x021C2},
    {"drbkarow", 0x02910},
    {"drcorn", 0x0231F},
    {"drcrop", 0x0230C},
    {"dscr", 0x1D4B9},
    {"dscy", 0x00455},
    {"dsol", 0x029F6},
    {"dstrok", 0x00111},
    {"dtdot", 0x022F1},
    {"dtri", 0x025BF},
    {"dtrif", 0x025BE},
    {"duarr", 0x021F5},
    {"duhar", 0x0296F},
    {"dwangle", 0x029A6},
    {"dzcy", 0x0045F},
    {"dzigrarr", 0x027FF},
    {"eDDot", 0x02A77},
    {"eDot", 0x02251},
    {"eacute", 0x000E9},
    {"easter", 0x02A6E},
    {"ecaron", 0x0011B},
    {"ecir", 0x02256},
    {"ecirc", 0x000EA},
    {"ecolon", 0x02255},
    {"ecy", 0x0044D},
    {"edot", 0x00117},
    {"ee", 0x02147},
    {"efDot", 0x02252},
    {"efr", 0x1D522},
    {"eg", 0x02A9A},
    {"egrave", 0x000E8},
    {"egs", 0x02A96},
    {"egsdot", 0x02A98},
    {"el", 0x02A99},
    {"elinters", 0x023E7},
    {"ell", 0x02113},
    {"els", 0x02A95},
    {"elsdot", 0x02A97},
    {"emacr", 0x00113},
    {"empty", 0x02205},
    {"emptyset", 0x02205},
    {"emptyv", 0x02205},
    {"emsp", 0x02003},
    {"emsp13", 0x02004},
    {"emsp14", 0x02005},
    {"eng", 0x0014B},
    {"ensp", 0x02002},
    {"eogon", 0x00119},
    {"eopf", 0x1D556},
    {"epar", 0x022D5},
    {"eparsl", 0x029E3},
    {"eplus", 0x02A71},
    {"epsi", 0x003B5},
    {"epsilon", 0x003B5},
    {"epsiv", 0x003F5},
    {"eqcirc", 0x02256},
    {"eqcolon", 0x02255},
    {"eqsim", 0x02242},
    {"eqslantgtr", 0x02A96},
    {"eqslantless", 0x02A95},
    {"equals", 0x0003D},
    {"equest", 0x0225F},
    {"equiv", 0x02261},
    {"equivDD", 0x02A78},
    {"eqvparsl", 0x029E5},
    {"erDot", 0x02253},
    {"erarr", 0x02971},
    {"escr", 0x0212F},
    {"esdot", 0x02250},
    {"esim", 0x02242},
    {"eta", 0x003B7},
    {"eth", 0x000F0},
    {"euml", 0x000EB},
    {"euro", 0x020AC},
    {"excl", 0x00021},
    {"exist", 0x02203},
    {"expectation", 0x02130},
    {"exponentiale", 0x02147},
    {"fallingdotseq", 0x02252},
    {"fcy", 0x00444},
    {"female", 0x02640},
    {"ffilig", 0x0FB03},
    {"fflig", 0x0FB00},
    {"ffllig", 0x0FB04},
    {"ffr", 0x1D523},
    {"filig", 0x0FB01},
    {"flat", 0x0266D},
    {"fllig", 0x0FB02},
    {"fltns", 0x025B1},
    {"fnof", 0x00192},
    {"fopf", 0x1D557},
    {"forall", 0x02200},
    {"fork", 0x022D4},
    {"forkv", 0x02AD9},
    {"fpartint", 0x02A0D},
    {"frac12", 0x000BD},
    {"frac13", 0x02153},
    {"frac14", 0x000BC},
    {"frac15", 0x02155},
    {"frac16", 0x02159},
    {"frac18", 0x0215B},
    {"frac23", 0x02154},
    {"frac25", 0x02156},
    {"frac34", 0x000BE},
    {"frac35", 0x02157},
    {"frac38", 0x0215C},
    {"frac45", 0x02158},
    {"frac56", 0x0215A},
    {"frac58", 0x0215D},
    {"frac78", 0x0215E},
    {"frasl", 0x02044},
    {"frown", 0x02322},
    {"fscr", 0x1D4BB},
    {"gE", 0x02267},
    {"gEl", 0x02A8C},
    {"gacute", 0x001F5},
    {"gamma", 0x003B3},
    {"gammad", 0x003DD},
    {"gap", 0x02A86},
    {"gbreve", 0x0011F},
    {"gcirc", 0x0011D},
    {"gcy", 0x00433},
    {"gdot", 0x00121},
    {"ge", 0x02265},
    {"gel", 0x022DB},
    {"geq", 0x02265},
    {"geqq", 0x02267},
    {"geqslant", 0x02A7E},
    {"ges", 0x02A7E},
    {"gescc", 0x02AA9},
    {"gesdot", 0x02A80},
    {"gesdoto", 0x02A82},
    {"gesdotol", 0x02A84},
    {"gesles", 0x02A94},
    {"gfr", 0x1D524},
    {"gg", 0x0226B},
    {"ggg", 0x022D9},
    {"gimel", 0x02137},
    {"gjcy", 0x00453},
    {"gl", 0x02277},
    {"glE", 0x02A92},
    {"gla", 0x02AA5},
    {"glj", 0x02AA4},
    {"gnE", 0x02269},
    {"gnap", 0x02A8A},
    {"gnapprox", 0x02A8A},
    {"gne", 0x02A88},
    {"gneq", 0x02A88},
    {"gneqq", 0x02269},
    {"gnsim", 0x022E7},
    {"gopf", 0x1D558},
    {"grave", 0x00060},
    {"gscr", 0x0210A},
    {"gsim", 0x02273},
    {"gsime", 0x02A8E},
    {"gsiml", 0x02A90},
    {"gt", 0x0003E},
    {"gtcc", 0x02AA7},
    {"gtcir", 0x02A7A},
    {"gtdot", 0x022D7},
    {"gtlPar", 0x02995},
    {"gtquest", 0x02A7C},
    {"gtrapprox", 0x02A86},
    {"gtrarr", 0x02978},
    {"gtrdot", 0x022D7},
    {"gtreqless", 0x022DB},
    {"gtreqqless", 0x02A8C},
    {"gtrless", 0x02277},
    {"gtrsim", 0x02273},
    {"hArr", 0x021D4},
    {"hairsp", 0x0200A},
    {"half", 0x000BD},
    {"hamilt", 0x0210B},
    {"hardcy", 0x0044A},
    {"harr", 0x02194},
    {"harrcir", 0x02948},
    {"harrw", 0x021AD},
    {"hbar", 0x0210F},
    {"hcirc", 0x00125},
    {"hearts", 0x02665},
    {"heartsuit", 0x02665},
    {"hellip", 0x02026},
    {"hercon", 0x022B9},
    {"hfr", 0x1D525},
    {"hksearow", 0x02925},
    {"hkswarow", 0x02926},
    {"hoarr", 0x021FF},
    {"homtht", 0x0223B},
    {"hookleftarrow", 0x021A9},
    {"hookrightarrow", 0x021AA},
    {"hopf", 0x1D559},
    {"horbar", 0x02015},
    {"hscr", 0x1D4BD},
    {"hslash", 0x0210F},
    {"hstrok", 0x00127},
    {"hybull", 0x02043},
    {"hyphen", 0x02010},
    {"iacute", 0x000ED},
    {"ic", 0x02063},
    {"icirc", 0x000EE},
    {"icy", 0x00438},
    {"iecy", 0x00435},
    {"iexcl", 0x000A1},
    {"iff", 0x021D4},
    {"ifr", 0x1D526},
    {"igrave", 0x000EC},
    {"ii", 0x02148},
    {"iiiint", 0x02A0C},
    {"iiint", 0x0222D},
    {"iinfin", 0x029DC},
    {"iiota", 0x02129},
    {"ijlig", 0x00133},
    {"imacr", 0x0012B},
    {"image", 0x02111},
    {"imagline", 0x02110},
    {"imagpart", 0x02111},
    {"imath", 0x00131},
    {"imof", 0x022B7},
    {"imped", 0x001B5},
    {"in", 0x02208},
    {"incare", 0x02105},
    {"infin", 0x0221E},
    {"infintie", 0x029DD},
    {"inodot", 0x00131},
    {"int", 0x0222B},
    {"intcal", 0x022BA},
    {"integers", 0x02124},
    {"intercal", 0x022BA},
    {"intlarhk", 0x02A17},
    {"intprod", 0x02A3C},
    {"iocy", 0x00451},
    {"iogon", 0x0012F},
    {"iopf", 0x1D55A},
    {"iota", 0x003B9},
    {"iprod", 0x02A3C},
    {"iquest", 0x000BF},
    {"iscr", 0x1D4BE},
    {"isin", 0x02208},
    {"isinE", 0x022F9},
    {"isindot", 0x022F5},
    {"isins", 0x022F4},
    {"isinsv", 0x022F3},
    {"isinv", 0x02208},
    {"it", 0x02062},
    {"itilde", 0x00129},
    {"iukcy", 0x00456},
    {"iuml", 0x000EF},
    {"jcirc", 0x00135},
    {"jcy", 0x00439},
    {"jfr", 0x1D527},
    {"jmath", 0x00237},
    {"jopf", 0x1D55B},
    {"jscr", 0x1D4BF},
    {"jsercy", 0x00458},
    {"jukcy", 0x00454},
    {"kappa", 0x003BA},
    {"kappav", 0x003F0},
    {"kcedil", 0x00137},
    {"kcy", 0x0043A},
    {"kfr", 0x1D528},
    {"kgreen", 0x00138},
    {"khcy", 0x00445},
    {"kjcy", 0x0045C},
    {"kopf", 0x1D55C},
    {"kscr", 0x1D4C0},
    {"lAarr", 0x021DA},
    {"lArr", 0x021D0},
    {"lAtail", 0x0291B},
    {"lBarr", 0x0290E},
    {"lE", 0x02266},
    {"lEg", 0x02A8B},
    {"lHar", 0x02962},
    {"lacute", 0x0013A},
    {"laemptyv", 0x029B4},
    {"lagran", 0x02112},
    {"lambda", 0x003BB},
    {"lang", 0x027E8},
    {"langd", 0x02991},
    {"langle", 0x027E8},
    {"lap", 0x02A85},
    {"laquo", 0x000AB},
    {"larr", 0x02190},
    {"larrb", 0x021E4},
    {"larrbfs", 0x0291F},
    {"larrfs", 0x0291D},
    {"larrhk", 0x021A9},
    {"larrlp", 0x021AB},
    {"larrpl", 0x02939},
    {"larrsim", 0x02973},
    {"larrtl", 0x021A2},
    {"lat", 0x02AAB},
    {"latail", 0x02919},
    {"late", 0x02AAD},
    {"lbarr", 0x0290C},
    {"lbbrk", 0x02772},
    {"lbrace", 0x0007B},
    {"lbrack", 0x0005B},
    {"lbrke", 0x0298B},
    {"lbrksld", 0x0298F},
    {"lbrkslu", 0x0298D},
    {"lcaron", 0x0013E},
    {"lcedil", 0x0013C},
    {"lceil", 0x02308},
    {"lcub", 0x0007B},
    {"lcy", 0x0043B},
    {"ldca", 0x02936},
    {"ldquo", 0x0201C},
    {"ldquor", 0x0201E},
    {"ldrdhar", 0x02967},
    {"ldrushar", 0x0294B},
    {"ldsh", 0x021B2},
    {"le", 0x02264},
    {"leftarrow", 0x02190},
    {"leftarrowtail", 0x021A2},
    {"leftharpoondown", 0x021BD},
    {"leftharpoonup", 0x021BC},
    {"leftleftarrows", 0x021C7},
    {"leftrightarrow", 0x02194},
    {"leftrightarrows", 0x021C6},
    {"leftrightharpoons", 0x021CB},
    {"leftrightsquigarrow", 0x021AD},
    {"leftthreetimes", 0x022CB},
    {"leg", 0x022DA},
    {"leq", 0x02264},
    {"leqq", 0x02266},
    {"leqslant", 0x02A7D},
    {"les", 0x02A7D},
    {"lescc", 0x02AA8},
    {"lesdot", 0x02A7F},
    {"lesdoto", 0x02A81},
    {"lesdotor", 0x02A83},
    {"lesges", 0x02A93},
    {"lessapprox", 0x02A85},
    {"lessdot", 0x022D6},
    {"lesseqgtr", 0x022DA},
    {"lesseqqgtr", 0x02A8B},
    {"lessgtr", 0x02276},
    {"lesssim", 0x02272},
    {"lfisht", 0x0297C},
    {"lfloor", 0x0230A},
    {"lfr", 0x1D529},
    {"lg", 0x02276},
    {"lgE", 0x02A91},
    {"lhard", 0x021BD},
    {"lharu", 0x021BC},
    {"lharul", 0x0296A},
    {"lhblk", 0x02584},
    {"ljcy", 0x00459},
    {"ll", 0x0226A},
    {"llarr", 0x021C7},
    {"llcorner", 0x0231E},
    {"llhard", 0x0296B},
    {"lltri", 0x025FA},
    {"lmidot", 0x00140},
    {"lmoust", 0x023B0},
    {"lmoustache", 0x023B0},
    {"lnE", 0x02268},
    {"lnap", 0x02A89},
    {"lnapprox", 0x02A89},
    {"lne", 0x02A87},
    {"lneq", 0x02A87},
    {"lneqq", 0x02268},
    {"lnsim", 0x022E6},
    {"loang", 0x027EC},
    {"loarr", 0x021FD},
    {"lobrk", 0x027E6},
    {"longleftarrow", 0x027F5},
    {"longleftrightarrow", 0x027F7},
    {"longmapsto", 0x027FC},
    {"longrightarrow", 0x027F6},
    {"looparrowleft", 0x021AB},
    {"looparrowright", 0x021AC},
    {"lopar", 0x02985},
    {"lopf", 0x1D55D},
    {"loplus", 0x02A2D},
    {"lotimes", 0x02A34},
    {"lowast", 0x02217},
    {"lowbar", 0x0005F},
    {"loz", 0x025CA},
    {"lozenge", 0x025CA},
    {"lozf", 0x029EB},
    {"lpar", 0x00028},
    {"lparlt", 0x02993},
    {"lrarr", 0x021C6},
    {"lrcorner", 0x0231F},
    {"lrhar", 0x021CB},
    {"lrhard", 0x0296D},
    {"lrm", 0x0200E},
    {"lrtri", 0x022BF},
    {"lsaquo", 0x02039},
    {"lscr", 0x1D4C1},
    {"lsh", 0x021B0},
    {"lsim", 0x02272},
    {"lsime", 0x02A8D},
    {"lsimg", 0x02A8F},
    {"lsqb", 0x0005B},
    {"lsquo", 0x02018},
    {"lsquor", 0x0201A},
    {"lstrok", 0x00142},
    {"lt", 0x0003C},
    {"ltcc", 0x02AA6},
    {"ltcir", 0x02A79},
    {"ltdot", 0x022D6},
    {"lthree", 0x022CB},
    {"ltimes", 0x022C9},
    {"ltlarr", 0x02976},
    {"ltquest", 0x02A7B},
    {"ltrPar", 0x02996},
    {"ltri", 0x025C3},
    {"ltrie", 0x022B4},
    {"ltrif", 0x025C2},
    {"lurdshar", 0x0294A},
    {"luruhar", 0x02966},
    {"mDDot", 0x0223A},
    {"macr", 0x000AF},
    {"male", 0x02642},
    {"malt", 0x02720},
    {"maltese", 0x02720},
    {"map", 0x021A6},
    {"mapsto", 0x021A6},
    {"mapstodown", 0x021A7},
    {"mapstoleft", 0x021A4},
    {"mapstoup", 0x021A5},
    {"marker", 0x025AE},
    {"mcomma", 0x02A29},
    {"mcy", 0x0043C},
    {"mdash", 0x02014},
    {"measuredangle", 0x02221},
    {"mfr", 0x1D52A},
    {"mho", 0x02127},
    {"micro", 0x000B5},
    {"mid", 0x02223},
    {"midast", 0x0002A},
    {"midcir", 0x02AF0},
    {"middot", 0x000B7},
    {"minus", 0x02212},
    {"minusb", 0x0229F},
    {"minusd", 0x02238},
    {"minusdu", 0x02A2A},
    {"mlcp", 0x02ADB},
    {"mldr", 0x02026},
    {"mnplus", 0x02213},
    {"models", 0x022A7},
    {"mopf", 0x1D55E},
    {"mp", 0x02213},
    {"mscr", 0x1D4C2},
    {"mstpos", 0x0223E},
    {"mu", 0x003BC},
    {"multimap", 0x022B8},
    {"mumap", 0x022B8},
    {"nLeftarrow", 0x021CD},
    {"nLeftrightarrow", 0x021CE},
    {"nRightarrow", 0x021CF},
    {"nVDash", 0x022AF},
    {"nVdash", 0x022AE},
    {"nabla", 0x02207},
    {"nacute", 0x00144},
    {"nap", 0x02249},
    {"napos", 0x00149},
    {"napprox", 0x02249},
    {"natur", 0x0266E},
    {"natural", 0x0266E},
    {"naturals", 0x02115},
    {"nbsp", 0x000A0},
    {"ncap", 0x02A43},
    {"ncaron", 0x00148},
    {"ncedil", 0x00146},
    {"ncong", 0x02247},
    {"ncup", 0x02A42},
    {"ncy", 0x0043D},
    {"ndash", 0x02013},
    {"ne", 0x02260},
    {"neArr", 0x021D7},
    {"nearhk", 0x02924},
    {"nearr", 0x02197},
    {"nearrow", 0x02197},
    {"nequiv", 0x02262},
    {"nesear", 0x02928},
    {"nexist", 0x02204},
    {"nexists", 0x02204},
    {"nfr", 0x1D52B},
    {"nge", 0x02271},
    {"ngeq", 0x02271},
    {"ngsim", 0x02275},
    {"ngt", 0x0226F},
    {"ngtr", 0x0226F},
    {"nhArr", 0x021CE},
    {"nharr", 0x021AE},
    {"nhpar", 0x02AF2},
    {"ni", 0x0220B},
    {"nis", 0x022FC},
    {"nisd", 0x022FA},
    {"niv", 0x0220B},
    {"njcy", 0x0045A},
    {"nlArr", 0x021CD},
    {"nlarr", 0x0219A},
    {"nldr", 0x02025},
    {"nle", 0x02270},
    {"nleftarrow", 0x0219A},
    {"nleftrightarrow", 0x021AE},
    {"nleq", 0x02270},
    {"nless", 0x0226E},
    {"nlsim", 0x02274},
    {"nlt", 0x0226E},
    {"nltri", 0x022EA},
    {"nltrie", 0x022EC},
    {"nmid", 0x02224},
    {"nopf", 0x1D55F},
    {"not", 0x000AC},
    {"notin", 0x02209},
    {"notinva", 0x02209},
    {"notinvb", 0x022F7},
    {"notinvc", 0x022F6},
    {"notni", 0x0220C},
    {"notniva", 0x0220C},
    {"notnivb", 0x022FE},
    {"notnivc", 0x022FD},
    {"npar", 0x02226},
    {"nparallel", 0x02226},
    {"npolint", 0x02A14},
    {"npr", 0x02280},
    {"nprcue", 0x022E0},
    {"nprec", 0x02280},
    {"nrArr", 0x021CF},
    {"nrarr", 0x0219B},
    {"nrightarrow", 0x0219B},
    {"nrtri", 0x022EB},
    {"nrtrie", 0x022ED},
    {"nsc", 0x02281},
    {"nsccue", 0x022E1},
    {"nscr", 0x1D4C3},
    {"nshortmid", 0x02224},
    {"nshortparallel", 0x02226},
    {"nsim", 0x02241},
    {"nsime", 0x02244},
    {"nsimeq", 0x02244},
    {"nsmid", 0x02224},
    {"nspar", 0x02226},
    {"nsqsube", 0x022E2},
    {"nsqsupe", 0x022E3},
    {"nsub", 0x02284},
    {"nsube", 0x02288},
    {"nsubseteq", 0x02288},
    {"nsucc", 0x02281},
    {"nsup", 0x02285},
    {"nsupe", 0x02289},
    {"nsupseteq", 0x02289},
    {"ntgl", 0x02279},
    {"ntilde", 0x000F1},
    {"ntlg", 0x02278},
    {"ntriangleleft", 0x022EA},
    {"ntrianglelefteq", 0x022EC},
    {"ntriangleright", 0x022EB},
    {"ntrianglerighteq", 0x022ED},
    {"nu", 0x003BD},
    {"num", 0x00023},
    {"numero", 0x02116},
    {"numsp", 0x02007},
    {"nvDash", 0x022AD},
    {"nvHarr", 0x02904},
    {"nvdash", 0x022AC},
    {"nvinfin", 0x029DE},
    {"nvlArr", 0x02902},
    {"nvrArr", 0x02903},
    {"nwArr", 0x021D6},
    {"nwarhk", 0x02923},
    {"nwarr", 0x02196},
    {"nwarrow", 0x02196},
    {"nwnear", 0x02927},
    {"oS", 0x024C8},
    {"oacute", 0x000F3},
    {"oast", 0x0229B},
    {"ocir", 0x0229A},
    {"ocirc", 0x000F4},
    {"ocy", 0x0043E},
    {"odash", 0x0229D},
    {"odblac", 0x00151},
    {"odiv", 0x02A38},
    {"odot", 0x02299},
    {"odsold", 0x029BC},
    {"oelig", 0x00153},
    {"ofcir", 0x029BF},
    {"ofr", 0x1D52C},
    {"ogon", 0x002DB},
    {"ograve", 0x000F2},
    {"ogt", 0x029C1},
    {"ohbar", 0x029B5},
    {"ohm", 0x003A9},
    {"oint", 0x0222E},
    {"olarr", 0x021BA},
    {"olcir", 0x029BE},
    {"olcross", 0x029BB},
    {"oline", 0x0203E},
    {"olt", 0x029C0},
    {"omacr", 0x0014D},
    {"omega", 0x003C9},
    {"omicron", 0x003BF},
    {"omid", 0x029B6},
    {"ominus", 0x02296},
    {"oopf", 0x1D560},
    {"opar", 0x029B7},
    {"operp", 0x029B9},
    {"oplus", 0x02295},
    {"or", 0x02228},
    {"orarr", 0x021BB},
    {"ord", 0x02A5D},
    {"order", 0x02134},
    {"orderof", 0x02134},
    {"ordf", 0x000AA},
    {"ordm", 0x000BA},
    {"origof", 0x022B6},
    {"oror", 0x02A56},
    {"orslope", 0x02A57},
    {"orv", 0x02A5B},
    {"oscr", 0x02134},
    {"oslash", 0x000F8},
    {"osol", 0x02298},
    {"otilde", 0x000F5},
    {"otimes", 0x02297},
    {"otimesas", 0x02A36},
    {"ouml", 0x000F6},
    {"ovbar", 0x0233D},
    {"par", 0x02225},
    {"para", 0x000B6},
    {"parallel", 0x02225},
    {"parsim", 0x02AF3},
    {"parsl", 0x02AFD},
    {"part", 0x02202},
    {"pcy", 0x0043F},
    {"percnt", 0x00025},
    {"period", 0x0002E},
    {"permil", 0x02030},
    {"perp", 0x022A5},
    {"pertenk", 0x02031},
    {"pfr", 0x1D52D},
    {"phi", 0x003C6},
    {"phiv", 0x003D5},
    {"phmmat", 0x02133},
    {"phone", 0x0260E},
    {"pi", 0x003C0},
    {"pitchfork", 0x022D4},
    {"piv", 0x003D6},
    {"planck", 0x0210F},
    {"planckh", 0x0210E},
    {"plankv", 0x0210F},
    {"plus", 0x0002B},
    {"plusacir", 0x02A23},
    {"plusb", 0x0229E},
    {"pluscir", 0x02A22},
    {"plusdo", 0x02214},
    {"plusdu", 0x02A25},
    {"pluse", 0x02A72},
    {"plusmn", 0x000B1},
    {"plussim", 0x02A26},
    {"plustwo", 0x02A27},
    {"pm", 0x000B1},
    {"pointint", 0x02A15},
    {"popf", 0x1D561},
    {"pound", 0x000A3},
    {"pr", 0x0227A},
    {"prE", 0x02AB3},
    {"prap", 0x02AB7},
    {"prcue", 0x0227C},
    {"pre", 0x02AAF},
    {"prec", 0x0227A},
    {"precapprox", 0x02AB7},
    {"preccurlyeq", 0x0227C},
    {"preceq", 0x02AAF},
    {"precnapprox", 0x02AB9},
    {"precneqq", 0x02AB5},
    {"precnsim", 0x022E8},
    {"precsim", 0x0227E},
    {"prime", 0x02032},
    {"primes", 0x02119},
    {"prnE", 0x02AB5},
    {"prnap", 0x02AB9},
    {"prnsim", 0x022E8},
    {"prod", 0x0220F},
    {"profalar", 0x0232E},
    {"profline", 0x02312},
    {"profsurf", 0x02313},
    {"prop", 0x0221D},
    {"propto", 0x0221D},
    {"prsim", 0x0227E},
    {"prurel", 0x022B0},
    {"pscr", 0x1D4C5},
    {"psi", 0x003C8},
    {"puncsp", 0x02008},
    {"qfr", 0x1D52E},
    {"qint", 0x02A0C},
    {"qopf", 0x1D562},
    {"qprime", 0x02057},
    {"qscr", 0x1D4C6},
    {"quaternions", 0x0210D},
    {"quatint", 0x02A16},
    {"quest", 0x0003F},
    {"questeq", 0x0225F},
    {"quot", 0x00022},
    {"rAarr", 0x021DB},
    {"rArr", 0x021D2},
    {"rAtail", 0x0291C},
    {"rBarr", 0x0290F},
    {"rHar", 0x02964},
    {"racute", 0x00155},
    {"radic", 0x0221A},
    {"raemptyv", 0x029B3},
    {"rang", 0x027E9},
    {"rangd", 0x02992},
    {"range", 0x029A5},
    {"rangle", 0x027E9},
    {"raquo", 0x000BB},
    {"rarr", 0x02192},
    {"rarrap", 0x02975},
    {"rarrb", 0x021E5},
    {"rarrbfs", 0x02920},
    {"rarrc", 0x02933},
    {"rarrfs", 0x0291E},
    {"rarrhk", 0x021AA},
    {"rarrlp", 0x021AC},
    {"rarrpl", 0x02945},
    {"rarrsim", 0x02974},
    {"rarrtl", 0x021A3},
    {"rarrw", 0x0219D},
    {"ratail", 0x0291A},
    {"ratio", 0x02236},
    {"rationals", 0x0211A},
    {"rbarr", 0x0290D},
    {"rbbrk", 0x02773},
    {"rbrace", 0x0007D},
    {"rbrack", 0x0005D},
    {"rbrke", 0x0298C},
    {"rbrksld", 0x0298E},
    {"rbrkslu", 0x02990},
    {"rcaron", 0x00159},
    {"rcedil", 0x00157},
    {"rceil", 0x02309},
    {"rcub", 0x0007D},
    {"rcy", 0x00440},
    {"rdca", 0x02937},
    {"rdldhar", 0x02969},
    {"rdquo", 0x0201D},
    {"rdquor", 0x0201D},
    {"rdsh", 0x021B3},
    {"real", 0x0211C},
    {"realine", 0x0211B},
    {"realpart", 0x0211C},
    {"reals", 0x0211D},
    {"rect", 0x025AD},
    {"reg", 0x000AE},
    {"rfisht", 0x0297D},
    {"rfloor", 0x0230B},
    {"rfr", 0x1D52F},
    {"rhard", 0x021C1},
    {"rharu", 0x021C0},
    {"rharul", 0x0296C},
    {"rho", 0x003C1},
    {"rhov", 0x003F1},
    {"rightarrow", 0x02192},
    {"rightarrowtail", 0x021A3},
    {"rightharpoondown", 0x021C1},
    {"rightharpoonup", 0x021C0},
    {"rightleftarrows", 0x021C4},
    {"rightleftharpoons", 0x021CC},
    {"rightrightarrows", 0x021C9},
    {"rightsquigarrow", 0x0219D},
    {"rightthreetimes", 0x022CC},
    {"ring", 0x002DA},
    {"risingdotseq", 0x02253},
    {"rlarr", 0x021C4},
    {"rlhar", 0x021CC},
    {"rlm", 0x0200F},
    {"rmoust", 0x023B1},
    {"rmoustache", 0x023B1},
    {"rnmid", 0x02AEE},
    {"roang", 0x027ED},
    {"roarr", 0x021FE},
    {"robrk", 0x027E7},
    {"ropar", 0x02986},
    {"ropf", 0x1D563},
    {"roplus", 0x02A2E},
    {"rotimes", 0x02A35},
    {"rpar", 0x00029},
    {"rpargt", 0x02994},
    {"rppolint", 0x02A12},
    {"rrarr", 0x021C9},
    {"rsaquo", 0x0203A},
    {"rscr", 0x1D4C7},
    {"rsh", 0x021B1},
    {"rsqb", 0x0005D},
    {"rsquo", 0x02019},
    {"rsquor", 0x02019},
    {"rthree", 0x022CC},
    {"rtimes", 0x022CA},
    {"rtri", 0x025B9},
    {"rtrie", 0x022B5},
    {"rtrif", 0x025B8},
    {"rtriltri", 0x029CE},
    {"ruluhar", 0x02968},
    {"rx", 0x0211E},
    {"sacute", 0x0015B},
    {"sbquo", 0x0201A},
    {"sc", 0x0227B},
    {"scE", 0x02AB4},
    {"scap", 0x02AB8},
    {"scaron", 0x00161},
    {"sccue", 0x0227D},
    {"sce", 0x02AB0},
    {"scedil", 0x0015F},
    {"scirc", 0x0015D},
    {"scnE", 0x02AB6},
    {"scnap", 0x02ABA},
    {"scnsim", 0x022E9},
    {"scpolint", 0x02A13},
    {"scsim", 0x0227F},
    {"scy", 0x00441},
    {"sdot", 0x022C5},
    {"sdotb", 0x022A1},
    {"sdote", 0x02A66},
    {"seArr", 0x021D8},
    {"searhk", 0x02925},
    {"searr", 0x02198},
    {"searrow", 0x02198},
    {"sect", 0x000A7},
    {"semi", 0x0003B},
    {"seswar", 0x02929},
    {"setminus", 0x02216},
    {"setmn", 0x02216},
    {"sext", 0x02736},
    {"sfr", 0x1D530},
    {"sfrown", 0x02322},
    {"sharp", 0x0266F},
    {"shchcy", 0x00449},
    {"shcy", 0x00448},
    {"shortmid", 0x02223},
    {"shortparallel", 0x02225},
    {"shy", 0x000AD},
    {"sigma", 0x003C3},
    {"sigmaf", 0x003C2},
    {"sigmav", 0x003C2},
    {"sim", 0x0223C},
    {"simdot", 0x02A6A},
    {"sime", 0x02243},
    {"simeq", 0x02243},
    {"simg", 0x02A9E},
    {"simgE", 0x02AA0},
    {"siml", 0x02A9D},
    {"simlE", 0x02A9F},
    {"simne", 0x02246},
    {"simplus", 0x02A24},
    {"simrarr", 0x02972},
    {"slarr", 0x02190},
    {"smallsetminus", 0x02216},
    {"smashp", 0x02A33},
    {"smeparsl", 0x029E4},
    {"smid", 0x02223},
    {"smile", 0x02323},
    {"smt", 0x02AAA},
    {"smte", 0x02AAC},
    {"softcy", 0x0044C},
    {"sol", 0x0002F},
    {"solb", 0x029C4},
    {"solbar", 0x0233F},
    {"sopf", 0x1D564},
    {"spades", 0x02660},
    {"spadesuit", 0x02660},
    {"spar", 0x02225},
    {"sqcap", 0x02293},
    {"sqcup", 0x02294},
    {"sqsub", 0x0228F},
    {"sqsube", 0x02291},
    {"sqsubset", 0x0228F},
    {"sqsubseteq", 0x02291},
    {"sqsup", 0x02290},
    {"sqsupe", 0x02292},
    {"sqsupset", 0x02290},
    {"sqsupseteq", 0x02292},
    {"squ", 0x025A1},
    {"square", 0x025A1},
    {"squarf", 0x025AA},
    {"squf", 0x025AA},
    {"srarr", 0x02192},
    {"sscr", 0x1D4C8},
    {"ssetmn", 0x02216},
    {"ssmile", 0x02323},
    {"sstarf", 0x022C6},
    {"star", 0x02606},
    {"starf", 0x02605},
    {"straightepsilon", 0x003F5},
    {"straightphi", 0x003D5},
    {"strns", 0x000AF},
    {"sub", 0x02282},
    {"subE", 0x02AC5},
    {"subdot", 0x02ABD},
    {"sube", 0x02286},
    {"subedot", 0x02AC3},
    {"submult", 0x02AC1},
    {"subnE", 0x02ACB},
    {"subne", 0x0228A},
    {"subplus", 0x02ABF},
    {"subrarr", 0x02979},
    {"subset", 0x02282},
    {"subseteq", 0x02286},
    {"subseteqq", 0x02AC5},
    {"subsetneq", 0x0228A},
    {"subsetneqq", 0x02ACB},
    {"subsim", 0x02AC7},
    {"subsub", 0x02AD5},
    {"subsup", 0x02AD3},
    {"succ", 0x0227B},
    {"succapprox", 0x02AB8},
    {"succcurlyeq", 0x0227D},
    {"succeq", 0x02AB0},
    {"succnapprox", 0x02ABA},
    {"succneqq", 0x02AB6},
    {"succnsim", 0x022E9},
    {"succsim", 0x0227F},
    {"sum", 0x02211},
    {"sung", 0x0266A},
    {"sup", 0x02283},
    {"sup1", 0x000B9},
    {"sup2", 0x000B2},
    {"sup3", 0x000B3},
    {"supE", 0x02AC6},
    {"supdot", 0x02ABE},
    {"supdsub", 0x02AD8},
    {"supe", 0x02287},
    {"supedot", 0x02AC4},
    {"suphsol", 0x027C9},
    {"suphsub", 0x02AD7},
    {"suplarr", 0x0297B},
    {"supmult", 0x02AC2},
    {"supnE", 0x02ACC},
    {"supne", 0x0228B},
    {"supplus", 0x02AC0},
    {"supset", 0x02283},
    {"supseteq", 0x02287},
    {"supseteqq", 0x02AC6},
    {"supsetneq", 0x0228B},
    {"supsetneqq", 0x02ACC},
    {"supsim", 0x02AC8},
    {"supsub", 0x02AD4},
    {"supsup", 0x02AD6},
    {"swArr", 0x021D9},
    {"swarhk", 0x02926},
    {"swarr", 0x02199},
    {"swarrow", 0x02199},
    {"swnwar", 0x0292A},
    {"szlig", 0x000DF},
    {"target", 0x02316},
    {"tau", 0x003C4},
    {"tbrk", 0x023B4},
    {"tcaron", 0x00165},
    {"tcedil", 0x00163},
    {"tcy", 0x00442},
    {"tdot", 0x020DB},
    {"telrec", 0x02315},
    {"tfr", 0x1D531},
    {"there4", 0x02234},
    {"therefore", 0x02234},
    {"theta", 0x003B8},
    {"thetasym", 0x003D1},
    {"thetav", 0x003D1},
    {"thickapprox", 0x02248},
    {"thicksim", 0x0223C},
    {"thinsp", 0x02009},
    {"thkap", 0x02248},
    {"thksim", 0x0223C},
    {"thorn", 0x000FE},
    {"tilde", 0x002DC},
    {"times", 0x000D7},
    {"timesb", 0x022A0},
    {"timesbar", 0x02A31},
    {"timesd", 0x02A30},
    {"tint", 0x0222D},
    {"toea", 0x02928},
    {"top", 0x022A4},
    {"topbot", 0x02336},
    {"topcir", 0x02AF1},
    {"topf", 0x1D565},
    {"topfork", 0x02ADA},
    {"tosa", 0x02929},
    {"tprime", 0x02034},
    {"trade", 0x02122},
    {"triangle", 0x025B5},
    {"triangledown", 0x025BF},
    {"triangleleft", 0x025C3},
    {"trianglelefteq", 0x022B4},
    {"triangleq", 0x0225C},
    {"triangleright", 0x025B9},
    {"trianglerighteq", 0x022B5},
    {"tridot", 0x025EC},
    {"trie", 0x0225C},
    {"triminus", 0x02A3A},
    {"triplus", 0x02A39},
    {"trisb", 0x029CD},
    {"tritime", 0x02A3B},
    {"trpezium", 0x023E2},
    {"tscr", 0x1D4C9},
    {"tscy", 0x00446},
    {"tshcy", 0x0045B},
    {"tstrok", 0x00167},
    {"twixt", 0x0226C},
    {"twoheadleftarrow", 0x0219E},
    {"twoheadrightarrow", 0x021A0},
    {"uArr", 0x021D1},
    {"uHar", 0x02963},
    {"uacute", 0x000FA},
    {"uarr", 0x02191},
    {"ubrcy", 0x0045E},
    {"ubreve", 0x0016D},
    {"ucirc", 0x000FB},
    {"ucy", 0x00443},
    {"udarr", 0x021C5},
    {"udblac", 0x00171},
    {"udhar", 0x0296E},
    {"ufisht", 0x0297E},
    {"ufr", 0x1D532},
    {"ugrave", 0x000F9},
    {"uharl", 0x021BF},
    {"uharr", 0x021BE},
    {"uhblk", 0x02580},
    {"ulcorn", 0x0231C},
    {"ulcorner", 0x0231C},
    {"ulcrop", 0x0230F},
    {"ultri", 0x025F8},
    {"umacr", 0x0016B},
    {"uml", 0x000A8},
    {"uogon", 0x00173},
    {"uopf", 0x1D566},
    {"uparrow", 0x02191},
    {"updownarrow", 0x02195},
    {"upharpoonleft", 0x021BF},
    {"upharpoonright", 0x021BE},
    {"uplus", 0x0228E},
    {"upsi", 0x003C5},
    {"upsih", 0x003D2},
    {"upsilon", 0x003C5},
    {"upuparrows", 0x021C8},
    {"urcorn", 0x0231D},
    {"urcorner", 0x0231D},
    {"urcrop", 0x0230E},
    {"uring", 0x0016F},
    {"urtri", 0x025F9},
    {"uscr", 0x1D4CA},
    {"utdot", 0x022F0},
    {"utilde", 0x00169},
    {"utri", 0x025B5},
    {"utrif", 0x025B4},
    {"uuarr", 0x021C8},
    {"uuml", 0x000FC},
    {"uwangle", 0x029A7},
    {"vArr", 0x021D5},
    {"vBar", 0x02AE8},
    {"vBarv", 0x02AE9},
    {"vDash", 0x022A8},
    {"vangrt", 0x0299C},
    {"varepsilon", 0x003F5},
    {"varkappa", 0x003F0},
    {"varnothing", 0x02205},
    {"varphi", 0x003D5},
    {"varpi", 0x003D6},
    {"varpropto", 0x0221D},
    {"varr", 0x02195},
    {"varrho", 0x003F1},
    {"varsigma", 0x003C2},
    {"vartheta", 0x003D1},
    {"vartriangleleft", 0x022B2},
    {"vartriangleright", 0x022B3},
    {"vcy", 0x00432},
    {"vdash", 0x022A2},
    {"vee", 0x02228},
    {"veebar", 0x022BB},
    {"veeeq", 0x0225A},
    {"vellip", 0x022EE},
    {"verbar", 0x0007C},
    {"vert", 0x0007C},
    {"vfr", 0x1D533},
    {"vltri", 0x022B2},
    {"vopf", 0x1D567},
    {"vprop", 0x0221D},
    {"vrtri", 0x022B3},
    {"vscr", 0x1D4CB},
    {"vzigzag", 0x0299A},
    {"wcirc", 0x00175},
    {"wedbar", 0x02A5F},
    {"wedge", 0x02227},
    {"wedgeq", 0x02259},
    {"weierp", 0x02118},
    {"wfr", 0x1D534},
    {"wopf", 0x1D568},
    {"wp", 0x02118},
    {"wr", 0x02240},
    {"wreath", 0x02240},
    {"wscr", 0x1D4CC},
    {"xcap", 0x022C2},
    {"xcirc", 0x025EF},
    {"xcup", 0x022C3},
    {"xdtri", 0x025BD},
    {"xfr", 0x1D535},
    {"xhArr", 0x027FA},
    {"xharr", 0x027F7},
    {"xi", 0x003BE},
    {"xlArr", 0x027F8},
    {"xlarr", 0x027F5},
    {"xmap", 0x027FC},
    {"xnis", 0x022FB},
    {"xodot", 0x02A00},
    {"xopf", 0x1D569},
    {"xoplus", 0x02A01},
    {"xotime", 0x02A02},
    {"xrArr", 0x027F9},
    {"xrarr", 0x027F6},
    {"xscr", 0x1D4CD},
    {"xsqcup", 0x02A06},
    {"xuplus", 0x02A04},
    {"xutri", 0x025B3},
    {"xvee", 0x022C1},
    {"xwedge", 0x022C0},
    {"yacute", 0x000FD},
    {"yacy", 0x0044F},
    {"ycirc", 0x00177},
    {"ycy", 0x0044B},
    {"yen", 0x000A5},
    {"yfr", 0x1D536},
    {"yicy", 0x00457},
    {"yopf", 0x1D56A},
    {"yscr", 0x1D4CE},
    {"yucy", 0x0044E},
    {"yuml", 0x000FF},
    {"zacute", 0x0017A},
    {"zcaron", 0x0017E},
    {"zcy", 0x00437},
    {"zdot", 0x0017C},
    {"zeetrf", 0x02128},
    {"zeta", 0x003B6},
    {"zfr", 0x1D537},
    {"zhcy", 0x00436},
    {"zigrarr", 0x021DD},
    {"zopf", 0x1D56B},
    {"zscr", 0x1D4CF},
    {"zwj", 0x0200D},
    {"zwnj", 0x0200C},
};
#define K_HTML_ENTITY_COUNT 2032


/* ---- character classes ---- */
static int h_is_ws(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

/* 1 = byte continues an attribute name (stops at whitespace, '=',
 * '>', '/'). One table load replaces the 4-way compare chain in the
 * attr-name scan loops (#1177, lever 1 tail). */
static const unsigned char h_attrname_lut[256] = {
    1,1,1,1,1,1,1,1,1,0,0,1,0,0,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    0,1,1,1,1,1,1,1,1,1,1,1,1,1,1,0,
    1,1,1,1,1,1,1,1,1,1,1,1,1,0,0,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
    1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,
};
static char h_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}
static int h_isalnum(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9');
}
/* Void / frameset-ok-clear classifications live in HTagInfo.
 * fo_void (bit0 void, bit1 frameset-ok clear) — see h_tag_infos. */

/* Raw-text elements: content runs to the case-insensitive close
 * tag, no markup inside. script/style take entities verbatim. */
static int h_is_raw(const char* name) {
    return strcmp(name, "script") == 0 || strcmp(name, "style") == 0;
}

static int h_is_heading(const char* n) {
    return n[0] == 'h' && n[1] >= '1' && n[1] <= '6' && n[2] == 0;
}

/* WHATWG: starts that close an open p in button scope
 * (13.2.6.4.7 "in body" block set + h/pre/form/li/dd/dt/plaintext/
 * hr/xmp). */
typedef struct {
    char name[16];
    uint8_t len;
    uint8_t special;   /* WHATWG 13.2.4 special set */
    uint8_t no_fmt;    /* never reconstructed (formatting) */
    uint8_t closes;    /* bit0: button-scope p-fence set (the
                        * h_p_closes walk gate); bit1: k_p_closers —
                        * replaced the per-close-tag strcmp scans
                        * (#1218 profile). */
    uint8_t fo_void;   /* bit0: void element; bit1: start tag
                        * clears frameset-ok (13.2.5.4.4) —
                        * replaced the k_void/k_fo_clear strcmp
                        * scans (#1218 profile). */
    uint8_t open_grp;  /* implied-end group when OPEN: bit0 p,
                        * bit1 li, bit2 dd|dt, bit3 td|th, bit4 tr,
                        * bit5 thead|tbody|tfoot, bit6 option,
                        * bit7 optgroup — h_closes_ids reads it
                        * straight off the open-stack ids. */
    uint8_t closes_grp;/* groups this START tag closes in the
                        * generic implied-end walk; bit0 is the
                        * k_p_closers set (== closes bit1), bit5
                        * excludes thead (a <thead> start does not
                        * close an open section). */
} HTagInfo;

static const HTagInfo* h_tag_lookup(const char* n);

/* Implied-end sets: a start tag in `closes` closes any open
 * element named `name` (HTML4 §7.5.4 / table model). The pair
 * sets live in h_tag_infos' open_grp/closes_grp columns now —
 * h_closes_ids evaluates them from the open-stack ids. */

/* ---- HTML entity decode: named table + numeric, lenient ---- */
/* #848: the old lookup was a linear scan with a strlen per entry
 * — O(2032 x len) per entity reference, superlinear in entity
 * count. A lazily-sorted pointer index turns each lookup into a
 * binary search. */
typedef const HtmlEnt* HtmlEntPtr;
static HtmlEntPtr h_ent_index[K_HTML_ENTITY_COUNT];
static int h_ent_sorted = 0;

static int h_ent_cmp(const void* a, const void* b) {
    return strcmp((*(const HtmlEntPtr*)a)->name,
                  (*(const HtmlEntPtr*)b)->name);
}

static uint32_t h_entity_lookup(const char* name, size_t len) {
    if (!h_ent_sorted) {
        for (size_t i = 0; i < K_HTML_ENTITY_COUNT; i++)
            h_ent_index[i] = &k_html_entities[i];
        qsort(h_ent_index, K_HTML_ENTITY_COUNT,
              sizeof(h_ent_index[0]), h_ent_cmp);
        h_ent_sorted = 1;
    }
    size_t lo = 0, hi = K_HTML_ENTITY_COUNT;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        const char* n = h_ent_index[mid]->name;
        int c = strncmp(n, name, len);
        if (c == 0 && n[len] != 0) c = 1;   /* entry longer than key */
        if (c == 0) return h_ent_index[mid]->cp;
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return 0;
}
/* Text-context decode (no attribute literal guard). */
/* WHATWG 13.2.5.84 numeric-reference end states: the C1 range
 * remaps through the Windows-1252 table (rows without an entry
 * stay as-is); everything else out of range, and surrogates and
 * NUL, become U+FFFD. */
static uint32_t h_numref_fix(long v) {
    static const struct { long from; uint32_t to; } k_c1[] = {
        {0x80, 0x20AC}, {0x82, 0x201A}, {0x83, 0x0192}, {0x84, 0x201E},
        {0x85, 0x2026}, {0x86, 0x2020}, {0x87, 0x2021}, {0x88, 0x02C6},
        {0x89, 0x2030}, {0x8A, 0x0160}, {0x8B, 0x2039}, {0x8C, 0x0152},
        {0x8E, 0x017D}, {0x91, 0x2018}, {0x92, 0x2019}, {0x93, 0x201C},
        {0x94, 0x201D}, {0x95, 0x2022}, {0x96, 0x2013}, {0x97, 0x2014},
        {0x98, 0x02DC}, {0x99, 0x2122}, {0x9A, 0x0161}, {0x9B, 0x203A},
        {0x9C, 0x0153}, {0x9E, 0x017E}, {0x9F, 0x0178},
    };
    if (v <= 0 || v > 0x10FFFF) return 0xFFFD;
    if (v >= 0xD800 && v <= 0xDFFF) return 0xFFFD;
    if (v >= 0x80 && v <= 0x9F)
        for (size_t i = 0; i < sizeof(k_c1) / sizeof(k_c1[0]); i++)
            if (k_c1[i].from == v) return k_c1[i].to;
    return (uint32_t)v;
}

static char* h_decode_ex(LeptrisMemoryPool* pool, const char* s,
                         const char* e, int in_attr, int whatwg,
                         size_t* out_len);
/* Body-text decode: WHATWG in-body NUL tokens are ignored — the
 * decoded run drops the byte instead of truncating at it (the
 * returned length is the compacted one; the string is NUL-free). */
static char* h_decode_body(LeptrisMemoryPool* pool, const char* s,
                           const char* e, int whatwg, size_t* out_len) {
    size_t len = (size_t)(e - s);
    /* #1218: entity-free, NUL-free runs — the dominant case on
     * well-formed pages — skip the entity state machine and the
     * NUL-strip pass: one bump alloc + memcpy. Identical output
     * (decode_ex passes non-'&' bytes verbatim; the strip is a
     * no-op without NULs). */
    if (len && !memchr(s, '&', len) && !memchr(s, '\0', len)) {
        char* fast = (char*)leptris_pool_alloc(pool, len + 1);
        if (!fast) return NULL;
        memcpy(fast, s, len);
        fast[len] = 0;
        if (out_len) *out_len = len;
        return fast;
    }
    {
    size_t n = 0;
    char* d = h_decode_ex(pool, s, e, 0, whatwg, &n);
    if (!d) return NULL;
    size_t r = 0, w = 0;
    while (r < n) {
        if (d[r] != 0) d[w++] = d[r];
        r++;
    }
    d[w] = 0;
    if (out_len) *out_len = w;
    return d;
    }
}
static size_t h_utf8_encode(uint32_t cp, char* out) {
    if (cp < 0x80) { out[0] = (char)cp; return 1; }
    if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        return 2;
    }
    if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        return 3;
    }
    out[0] = (char)(0xF0 | (cp >> 18));
    out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
    out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
    out[3] = (char)(0x80 | (cp & 0x3F));
    return 4;
}

/* Decode entities in [s, e) into a pooled NUL-terminated copy.
 * Unknown references pass through verbatim (HTML is lenient). */
/* WHATWG 12.2.5.73: the legacy HTML4 references that are
 * valid WITHOUT the trailing ';'. */
static const char* const k_legacy_ent[] = {
    "AElig", "AMP",   "Aacute", "Acirc",  "Agrave", "Atilde",
    "Auml",  "COPY",  "Ccedil", "ETH",    "Eacute", "Ecirc",
    "Egrave", "Euml", "GT",     "Iacute", "Icirc",  "Igrave",
    "Iuml",  "Ntilde", "Oacute", "Ocirc", "Ograve", "Oslash",
    "Otilde", "Ouml", "QUOT",   "REG",    "THORN",  "Uacute",
    "Ucirc", "Ugrave", "Uuml",  "Yacute", "aacute", "acirc",
    "acute", "aelig", "agrave", "amp",    "aring",  "atilde",
    "auml",  "brvbar", "ccedil", "cedil", "cent",   "copy",
    "curren", "deg",  "divide", "eacute", "ecirc",  "egrave",
    "eth",   "euml",  "frac12", "frac14", "frac34", "gt",
    "iacute", "icirc", "iexcl", "igrave", "iquest", "iuml",
    "laquo", "lt",    "macr",   "micro",  "middot", "nbsp",
    "not",   "ntilde", "oacute", "ocirc", "ograve", "ordf",
    "ordm",  "oslash", "otilde", "ouml",  "para",   "plusmn",
    "pound", "quot",  "raquo",  "reg",    "sect",   "shy",
    "sup1",  "sup2",  "sup3",   "szlig",  "thorn",  "times",
    "uacute", "ucirc", "ugrave", "uml",   "uuml",   "yacute",
    "yen",   "yuml",  NULL};
static int h_is_legacy_ent(const char* s, size_t n) {
    for (int i = 0; k_legacy_ent[i]; i++) {
        const char* t = k_legacy_ent[i];
        size_t tl = strlen(t);
        if (tl == n) {
            size_t j = 0;
            for (; j < n; j++)
                if (s[j] != t[j]) break;
            if (j == n) return 1;
        }
    }
    return 0;
}

static char* h_decode_ex(LeptrisMemoryPool* pool, const char* s,
                         const char* e, int in_attr, int whatwg,
                         size_t* out_len) {
    size_t cap = (size_t)(e - s) + 8;
    char* out = (char*)leptris_pool_alloc(pool, cap);
    if (!out) return NULL;
    size_t len = 0;
    while (s < e) {
        if (*s == '&') {
            uint32_t cp = 0, cp2 = 0;
            const char* adv = NULL;
            /* WHATWG 12.2.5.78: numeric references decode with
             * or without the ';' (html4/libxml2 mode keeps the
             * strict ';' form). */
            if (s + 1 < e && s[1] == '#') {
                const char* q = s + 2;
                int hex = 0;
                if (q < e && (*q == 'x' || *q == 'X')) {
                    hex = 1;
                    q++;
                }
                const char* ds = q;
                while (q < e &&
                       (hex ? ((*q >= '0' && *q <= '9') ||
                               (*q >= 'a' && *q <= 'f') ||
                               (*q >= 'A' && *q <= 'F'))
                            : (*q >= '0' && *q <= '9')))
                    q++;
                if (q > ds) {
                    char buf[16];
                    size_t dn = (size_t)(q - ds);
                    if (dn > sizeof(buf) - 1) dn = sizeof(buf) - 1;
                    memcpy(buf, ds, dn);
                    buf[dn] = 0;
                    long v = strtol(buf, NULL, hex ? 16 : 10);
                    if (whatwg) {
                        /* 13.2.5.84 end states: overflow saturates
                         * at LONG_MAX (strtol) and lands in the
                         * FFFD bucket with everything else; the
                         * missing semicolon is tolerated. */
                        cp = h_numref_fix(v);
                        /* Character references are decoded after input
                         * preprocessing: &#x0D; stays U+000D in the
                         * tree (plain-text-unsafe:1 expects the CR,
                         * not an LF). */
                        adv = q;
                        if (adv < e && *adv == ';') adv++;
                    } else {
                        int ok = v > 0 && v <= 0x10FFFF;
                        ok = ok && q < e && *q == ';';
                        if (ok) {
                            cp = (uint32_t)v;
                            adv = q;
                            if (adv < e && *adv == ';') adv++;
                        }
                    }
                }
            } else {
                /* WHATWG 12.2.5.73: longest-prefix named match.
                 * With the ';' any table name matches; without it
                 * only the legacy subset — and in attributes not
                 * when '=' or an alphanumeric follows. */
                const char* sc = s + 1;
                size_t probe = 0;
                while (sc < e && *sc != ';' && probe < 40 &&
                       h_isalnum(*sc)) {
                    sc++;
                    probe++;
                }
                int semi = (sc < e && *sc == ';');
                if (!whatwg) {
                    /* html4/libxml2 compat: ';' required, whole
                     * run exact. */
                    if (semi)
                        cp = h_entity_lookup(s + 1, probe);
                    if (cp) adv = sc + 1;
                }
                for (size_t tl = probe; tl > 0 && !cp; tl--) {
                    if (tl == probe && semi) {
                        cp = h_entity_lookup(s + 1, tl);
                        if (cp) {
                            adv = sc + 1;
                        } else if (h_entity2_lookup(s + 1, tl, &cp,
                                                    &cp2)) {
                            adv = sc + 1;
                        }
                    }
                    if (whatwg && !cp && !(tl == probe && semi) &&
                        h_is_legacy_ent(s + 1, tl)) {
                        const char* nx = s + 1 + tl;
                        if (!in_attr ||
                            !(nx < e &&
                              (*nx == '=' || h_isalnum(*nx)))) {
                            cp = h_entity_lookup(s + 1, tl);
                            if (cp) adv = nx;
                        }
                    }
                }
            }
            if (cp && adv) {
                if (len + 8 >= cap) { /* bounded: probe <= 40 bytes */ }
                len += h_utf8_encode(cp, out + len);
                if (cp2)
                    len += h_utf8_encode(cp2, out + len);
                s = adv;
                continue;
            }
        }
        if (len + 1 >= cap) { out = NULL; return NULL; }
        out[len++] = *s++;
    }
    out[len] = 0;
    if (out_len) *out_len = len;
    return out;
}

/* ---- #659 script-data state machine (WHATWG 13.2.5.5-.33) ----
 *
 * The coarse esc/dbl/lt flags were falsified by the corpus (the
 * '<!--'-EOF pairs split only on the real dash states). This is the
 * faithful machine over the scanner subset the tree builder needs:
 * the close-tag boundary, the escape/double-escape lifecycles, and
 * the EOF U+FFFD classification. EOF calibration note: html5lib's
 * expected trees emit the U+FFFD tail for ALL single-escaped states
 * (escaped, escaped-dash, escaped-dash-dash) at EOF - the current
 * spec text limits it to the dash states; the corpus is the gate, so
 * the machine follows the corpus. Raw-text NULs decode to U+FFFD
 * (.5/.20/.34 NULL rows). */
enum {
    SD_DATA, SD_LT, SD_ESC_START, SD_ESC_START_DASH,
    SD_ESC, SD_ESC_DASH, SD_ESC_DASH_DASH,
    SD_ESC_LT, SD_END_OPEN, SD_END_NAME,
    SD_DBL, SD_DBL_DASH, SD_DBL_DASH_DASH, SD_DBL_LT,
    SD_DBL_END_NAME
};

static int h_sd_is_delim(char c) {
    return c == '>' || c == '/' || c == ' ' || c == '\t' ||
           c == '\n' || c == '\r' || c == '\f';
}

/* Scan script data from rs; returns the content end (the '<' of the
 * closing tag, or end). *eof_fffd reports the corpus-calibrated EOF
 * U+FFFD. */
static const char* h_script_scan(const char* rs, const char* end,
                                 int* eof_fffd) {
    int st = SD_DATA;
    *eof_fffd = 0;
    const char* p = rs;
    while (p < end) {
        char c = *p;
        switch (st) {
            case SD_DATA:
                if (c == '<') st = SD_LT;
                p++;
                break;
            case SD_LT:
                if (c == '/') {
                    st = SD_END_NAME;
                    /* fall through the name loop below: reconsume
                     * at the first name byte */
                    p++;
                    const char* nm = p;
                    int k = 0;
                    while (p < end && k < 6) {
                        if (h_lower(*p) != "script"[k]) break;
                        p++; k++;
                    }
                    if (k == 6 && p < end && h_sd_is_delim(*p)) {
                        return nm - 2;   /* close boundary */
                    }
                    /* mismatch: bytes stay content; back to data */
                    st = SD_DATA;
                    break;
                }
                if (c == '!') { st = SD_ESC_START; p++; break; }
                st = SD_DATA;
                break;   /* reconsume c (a second '<' reopens LT) */
            case SD_ESC_START:
                if (c == '-') { st = SD_ESC_START_DASH; p++; break; }
                st = SD_DATA;
                p++;
                break;
            case SD_ESC_START_DASH:
                if (c == '-') { st = SD_ESC_DASH_DASH; p++; break; }
                st = SD_DATA;
                p++;
                break;
            case SD_ESC:
                if (c == '-') { st = SD_ESC_DASH; p++; break; }
                if (c == '<') { st = SD_ESC_LT; p++; break; }
                p++;
                break;
            case SD_ESC_DASH:
                if (c == '-') { st = SD_ESC_DASH_DASH; p++; break; }
                if (c == '<') { st = SD_ESC_LT; p++; break; }
                st = SD_ESC;
                p++;
                break;
            case SD_ESC_DASH_DASH:
                if (c == '<') { st = SD_ESC_LT; p++; break; }
                if (c == '>') { st = SD_DATA; p++; break; }
                if (c == '-') { p++; break; }
                st = SD_ESC;
                p++;
                break;
            case SD_ESC_LT:
                if (c == '/') {
                    st = SD_END_NAME;
                    p++;
                    const char* nm2 = p;
                    int k2 = 0;
                    while (p < end && k2 < 6) {
                        if (h_lower(*p) != "script"[k2]) break;
                        p++; k2++;
                    }
                    if (k2 == 6 && p < end && h_sd_is_delim(*p)) {
                        return nm2 - 2;
                    }
                    st = SD_ESC;   /* mismatch: escaped text */
                    break;
                }
                if (h_isalnum(c)) {
                    /* <script (open) inside escaped -> double. The
                     * delimiter gates entry: '<sCrIpt\'' stays
                     * escaped (13.2.5.23). */
                    int k3 = 0;
                    while (p < end && k3 < 6) {
                        if (h_lower(*p) != "script"[k3]) break;
                        p++; k3++;
                    }
                    st = (k3 == 6 && p < end && h_sd_is_delim(*p))
                        ? SD_DBL : SD_ESC;
                    break;
                }
                st = SD_ESC;
                break;   /* reconsume c (a second '<' reopens LT) */
            case SD_END_NAME:
                /* unreachable: resolved inline above */
                st = SD_DATA;
                p++;
                break;
            case SD_DBL:
                if (c == '-') { st = SD_DBL_DASH; p++; break; }
                if (c == '<') { st = SD_DBL_LT; p++; break; }
                p++;
                break;
            case SD_DBL_DASH:
                if (c == '-') { st = SD_DBL_DASH_DASH; p++; break; }
                if (c == '<') { st = SD_DBL_LT; p++; break; }
                st = SD_DBL;
                p++;
                break;
            case SD_DBL_DASH_DASH:
                if (c == '<') { st = SD_DBL_LT; p++; break; }
                if (c == '>') { st = SD_DATA; p++; break; }
                if (c == '-') { p++; break; }
                st = SD_DBL;
                p++;
                break;
            case SD_DBL_LT:
                if (c == '/') {
                    st = SD_DBL_END_NAME;
                    p++;
                    int k4 = 0;
                    while (p < end && k4 < 6) {
                        if (h_lower(*p) != "script"[k4]) break;
                        p++; k4++;
                    }
                    if (k4 == 6 && p < end && h_sd_is_delim(*p)) {
                        st = SD_ESC;   /* double-escape END: one level
                                        * back to ESCAPED, not data -
                                        * a later '<script>' re-enters */
                    } else {
                        st = SD_DBL;
                    }
                    break;
                }
                st = SD_DBL;
                break;   /* reconsume c (a second '<' reopens LT) */
            case SD_DBL_END_NAME:
                st = SD_DBL;
                p++;
                break;
            default:
                p++;
                break;
        }
    }
    /* EOF: the corpus emits NO trailing U+FFFD for any script-data
     * state (tests16:269 '<!--' and :284 '<!--a' both end clean) -
     * eof_fffd stays 0. */
    (void)st;
    return end;
}

/* WHATWG raw-text NUL mapping: U+0000 emits U+FFFD (EF BF BD) in
 * script data and the other raw states. The mapped copy holds no
 * NUL bytes, so it is a clean C string. */
static char* h_nul_fffd_copy(LeptrisMemoryPool* pool, const char* s,
                             size_t n, int eof_fffd) {
    size_t cap = n * 3 + 4 + 1;
    char* out = (char*)leptris_pool_alloc(pool, cap);
    if (!out) return NULL;
    size_t len = 0;
    for (size_t i = 0; i < n; i++) {
        if (s[i] == '\0') {
            out[len++] = (char)0xEF;
            out[len++] = (char)0xBF;
            out[len++] = (char)0xBD;
        } else {
            out[len++] = s[i];
        }
    }
    if (eof_fffd) {
        out[len++] = (char)0xEF;
        out[len++] = (char)0xBF;
        out[len++] = (char)0xBD;
    }
    out[len] = 0;
    return out;
}

/* ---- builder ---- */
typedef struct {
    struct leptris_document* doc;
    LeptrisMemoryPool* pool;
    LeptrisElement open[256];
    /* #659 foreign content: per-slot namespace of the open stack
     * (0 HTML, 1 SVG, 2 MathML) — parallel to open[]. */
    uint8_t open_ns[256];
    /* #1225: last child of each open element — the builder's own
     * O(1) append tail. The doc-level direct-mapped tail cache
     * loses a persistent parent to an address collision roughly
     * every 1KB of fresh pool allocations; each miss walks the
     * whole child chain, which is quadratic on table/text-heavy
     * pages. Slots are refreshed on push (NULL) and by hb_put. */
    LeptrisNodeRef open_tail[256];
    /* #1218 slice 2: the doc-owned input copy — borrowed text
     * nodes point into it. */
    char* owned;
    /* #1218: per-slot tag id (h_tag_infos index, 255 unknown) —
     * the in-select / template-fence / table-context stack walks
     * become integer compares instead of per-element name fetch +
     * strcmp chains. Set at push; pops truncate depth, so the
     * parallel array needs no pop logic. */
    uint8_t open_id[256];
    size_t depth;
    LeptrisElement root;        /* first top-level element */
    LeptrisNodeRef top_head;    /* top-level chain: text, comments, root */
    LeptrisNodeRef top_tail;
    /* #659 WHATWG initial mode: comments tokenized while the
     * document is still in its initial phase (no start/end tag,
     * no non-whitespace text yet) are children of the DOCUMENT —
     * kept ahead of the tree at commit (html4 keeps the libxml2
     * shape). */
    int left_initial;
    /* #659: a non-head-only start tag has been seen — the parser
     * is in (implicit) body territory. Gates the 13.2.6.4.17
     * stray-</p> rule: before-head/in-head contexts IGNORE the
     * tag instead (HtmlParse.BeforeHeadCommentsStayHtmlChildren). */
    int body_seen;
    LeptrisNodeRef prolog_head, prolog_tail;
    /* #659 master mode flag (the per-slice flags below derive from
     * the same html_parse_shared arg). */
    int whatwg;
    /* #1771: the parse-lint channel — record the §13.2.5
     * parse-error token stream when the option bit is set. The
     * input base + length turn token offsets into 1-based
     * line/column at emit (amortized: last-line memo). */
    int collect_errors;
    const char* input_base;
    size_t input_len;
    size_t err_line_memo_off;
    int err_line_memo;
    /* #659 frameset mode (WHATWG): a <frameset> before any body
     * content REPLACES the body — the commit synthesis emits
     * html > [head, frameset]. */
    int frameset;
    /* 13.2.5.4.4 frameset-ok: true until non-whitespace body text
     * or one of the enumerated start tags; a <frameset> converts
     * the body only while this is true (NUL chars are ignored in
     * body and do NOT clear it — plain-text-unsafe.dat 2/3/5/6). */
    int frameset_ok;
    /* #659 document quirks mode (WHATWG 13.2.6.4.7): a <table>
     * start tag keeps an open <p> ONLY in quirks mode; standards
     * and limited-quirks modes close it. Default is quirks (no
     * doctype); an accepted doctype classifies it. */
    int quirks;
    /* #659: structural <head>/<body> tags are dropped but their
     * ATTRIBUTES land on the synthesized elements (name/value
     * pool-string pairs). */
    char* head_attrs[32];
    int head_attr_n;
    char* body_attrs[32];
    int body_attr_n;
    char* html_attrs[32];
    int html_attr_n;
    /* #659 an <html> start tag has been seen (opened at least once)
     * — later <html> starts merge attributes onto it and drop
     * (13.2.6.3: every mode but "in template"). */
    int html_seen;
    /* #659 form pointer: a <form> start tag while a form is open
     * is ignored (13.2.6.4.7); </form> clears it. */
    int form_open;
    /* #659 the CURRENT start tag is <input type=hidden> (raw
     * scan; the element's attrs are not set at foster time). */
    int input_hidden_tag;
    /* #659 set at </table>: text flushes just after do NOT
     * reconstruct (tests1:21 X bare); formatting starts still
     * do (tests1:31 a5 wraps <b>X</b>C). */
    int post_table_text;
    /* #659 "before head" boundary (tests19:87): a structural <head>
     * tag starts the head phase — comments after it are head
     * content, comments before it stay html-prefix children.
     * head_tag_tail is the last top-chain node appended before the
     * tag (NULL = nothing, or an explicit <html> owns the run). */
    int head_tag_seen;
    LeptrisNodeRef head_tag_tail;
    /* #659 "after head" (tests19:3): </head> ends the head phase —
     * later comments are html children BETWEEN head and body.
     * #659 "after body" (tests19:21): </body> records the last
     * top-chain node — nodes appended later stay html children
     * AFTER the body. */
    int head_end_seen;
    LeptrisNodeRef head_end_tail;
    /* #659 </html> was seen (tests1:93): everything after it is
     * body content — even head-eligible elements (</head> alone
     * keeps processing them into the head, 13.2.6.4.3). */
    int after_html;
    LeptrisNodeRef ab_body_last;
    int html_tag_seen;
    LeptrisNodeRef epilog_first, epilog_last;
    /* #659 "after frameset" (13.2.6.4.19, tests6:8-12): the
     * frameset element CLOSED — later start tags drop except
     * noframes/frame, whitespace text stays an html child,
     * non-whitespace text drops. */
    int after_frameset;
    /* #659 "after body" (tests19:21): </body> was seen — later
     * comments/PIs divert to the html level (children after the
     * body); text and elements keep flowing into the body. */
    int after_body;
    /* #659 after-body mode restore (webkit01:24-27): a non-ws
     * character token in "after body"/"after after body" switches
     * the mode back to "in body" — subsequent comments then belong
     * INSIDE the body again. Whitespace inserts without the
     * switch, so the divert stays armed. Re-armed by each
     * </body>/</html> token. */
    int after_body_done;
    /* Verdict bookkeeping only (never gates tree placement): the
     * AfterBody startTagOther error has fired for this phase. */
    int after_body_diag_done;
    /* #659 two-mode split: leptris_parse_html_string is the WHATWG
     * engine (full "in head" set: script/style/noscript/template
     * ... lift into the implied head); the new
     * leptris_parse_html4_string keeps the libxml2/Nokogiri compat
     * shape (title/meta/link/base only — libxml2 leaves leading
     * script/style in body). */
    int whatwg_head_set;
    /* #659: a structural <body> was seen (lift_closed) — the
     * head-lift run may not extend past lift_boundary, the last
     * node appended before it (NULL = nothing was). */
    int lift_closed;
    LeptrisNodeRef lift_boundary;
    /* #659: a STRUCTURAL <body> tag was seen (vs implied body
     * content, which also closes the lift window). Only this ends
     * the "in head noscript" phase outright. */
    int body_tag_seen;
    /* #659 foster parenting: WHATWG 12.2.6.1 — text (and non-table
     * elements) arriving with a table-context insertion point go
     * BEFORE the table in its parent. libxml2 keeps them in the
     * table; the html4 entry does not foster. Same mode arg. */
    int whatwg_foster;
    /* #659 adoption agency (simplified 8.2.5.4): formatting
     * elements open ABOVE a matched close are cloned and reopened
     * at the new insertion point, so misnested content keeps its
     * formatting scope (<b>1<i>2</b>3</i> -> <b>1<i>2</i></b><i>3
     * </i>). libxml2 pops them away; html4 keeps that shape. */
    int whatwg_adopt;
    /* #659 WHATWG list of active formatting elements (13.2.4.3):
     * each entry is the element created for its token (clones are
     * re-created from it); markers (el == NULL, afe_marker == 1)
     * fence applet/object/marquee/td/th/caption scopes so
     * formatting cannot leak in or out. */
    LeptrisElement afe[64];
    unsigned char afe_marker[64];
    /* Marker kind: 1 = pushed by a <table> start, 0 = cell/scope.
     * The a-dup close ignores TABLE markers (an inner table must
     * not hide an in-cell formatting entry) but stops at CELL
     * markers (tests1:31/102 vs the adoption greens). */
    unsigned char afe_mkind[64];
    int afe_n;
    /* #659 per-template insertion mode, indexed by the template's
     * open-stack index (see h_tmpl_content_start). */
    unsigned char tmpl_mode[256];
    /* Internal fragment-context wrapper: when a root foreign wrapper
     * carries data-moxml-fctx-root, tokens seen after the wrapper is
     * popped by a breakout are parsed with the context element as
     * adjusted current node (WHATWG fragment parsing). */
    int fctx_active;
    int fctx_ns;
    size_t fctx_base;
} HBuilder;

/* Pool a NUL-terminated ASCII-lowercased copy of [s, s+len). */
static char* h_pooled_lower(LeptrisMemoryPool* pool, const char* s,
                            size_t len) {
    char* out = (char*)leptris_pool_alloc(pool, len + 1);
    if (!out) return NULL;
    for (size_t i = 0; i < len; i++) out[i] = h_lower(s[i]);
    out[len] = 0;
    return out;
}

static void h_top_append(HBuilder* b, LeptrisNodeRef n) {
    if (!b->top_tail) b->top_head = n;
    else leptris_node_set_next_sibling(b->top_tail, n);
    b->top_tail = n;
}

static int h_ieq_raw(const char* a, const char* bname);

/* #659: is the top chain still nothing but head-liftable
 * content (so a <frameset> may still replace the body)? */
static int h_body_still_empty(HBuilder* b) {
    for (LeptrisNodeRef n = b->top_head; n;
         n = leptris_node_get_next_sibling(n)) {
        int ty = leptris_node_get_type(n);
        if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
            const char* nm = leptris_element_name((LeptrisElement)n);
            if (!(h_ieq_raw(nm, "title") || h_ieq_raw(nm, "meta") ||
                  h_ieq_raw(nm, "link") || h_ieq_raw(nm, "base") ||
                  h_ieq_raw(nm, "basefont") ||
                  h_ieq_raw(nm, "bgsound") ||
                  h_ieq_raw(nm, "script") || h_ieq_raw(nm, "style") ||
                  h_ieq_raw(nm, "noscript") ||
                  h_ieq_raw(nm, "noframes") ||
                  h_ieq_raw(nm, "template") ||
                  /* an explicit <html> in the chain is structural,
                   * not body content (tests18:5). */
                  h_ieq_raw(nm, "html")))
                return 0;
        } else if (ty == LEPTRIS_NODE_TYPE_TEXT) {
            const char* t = leptris_text_node_get_content(n);
            if (t)
                for (const char* p = t; *p; p++)
                    if (*p != ' ' && *p != '\t' && *p != '\n' &&
                        *p != '\r')
                        return 0;
        }
        /* comments/PIs are neutral */
    }
    return 1;
}

/* #659: <noscript> opened in the head phase (scripting off) —
 * WHATWG 12.2.6.4.5 "in head noscript": head content and
 * comments stay inside; the first body-ish token pops it. */
/* #1218 slice 6: tentative decls — this check sits above the
 * id globals; definitions follow with the classifier cluster. */
static uint8_t h_id_noscript, h_id_html;

/* #729: the chain the head/body split walks is the top-level chain
 * when no explicit <html> is open; with an explicit <html> element
 * open (depth >= 1, html at the stack bottom) it is that element's
 * child list. The before/after markers the split compares against
 * (head_tag_tail / head_end_tail / lift_boundary) must name the same
 * chain's last node before the token — storing top_tail there named
 * the html element itself (or NULL), so every marker comparison
 * missed on explicit-html documents and a leading whitespace text
 * collapsed the whole head run. */
static LeptrisNodeRef h_split_chain_tail(HBuilder* b) {
    if (b->depth >= 1 && b->open[0] &&
        b->open_id[0] == h_id_html)
        return (LeptrisNodeRef)leptris_node_last_child_internal(
            (LeptrisNode*)b->open[0]);
    return b->top_tail;
}

static int h_in_head_noscript(HBuilder* b) {
    if (!b->whatwg || b->body_tag_seen || b->depth < 1 ||
        !h_body_still_empty(b))
        return 0;
    /* [noscript] at the top, or [html..., noscript] when the
     * html tag was explicit (tests18:5: <html><noscript> keeps
     * two html entries on the stack). */
    if (b->open_id[b->depth - 1] != h_id_noscript)
        return 0;
    for (size_t i = 0; i + 1 < b->depth; i++)
        if (b->open_id[i] != h_id_html)
            return 0;
    return 1;
}

/* #659: stash the attributes of a dropped structural tag —
 * pool-owned flat name/value pairs, applied to the synthesized
 * element at commit. */
static void h_diag(HBuilder* b, const char* code, size_t off,
                   const char* fmt, ...);
static void h_stash_attrs(HBuilder* b, const char* q, const char* end,
                          char** attrs, int* n) {
    while (q < end && *q != '>' && *n + 1 < 32) {
        while (q < end && h_is_ws(*q)) q++;
        if (q >= end || *q == '>') break;
        if (*q == '/') {
            q++;
            continue;
        }
        const char* as = q;
        while (q < end && h_attrname_lut[(unsigned char)*q]) q++;
        size_t alen = (size_t)(q - as);
        if (!alen) {
            q++;
            continue;
        }
        char* aname = h_pooled_lower(b->pool, as, alen);
        const char* vs = NULL;
        size_t vlen = 0;
        const char* scan = q;
        while (scan < end && h_is_ws(*scan)) scan++;
        if (scan < end && *scan == '=') {
            scan++;
            while (scan < end && h_is_ws(*scan)) scan++;
            if (scan < end && (*scan == '\'' || *scan == '"')) {
                char quote = *scan++;
                vs = scan;
                while (scan < end && *scan != quote) scan++;
                vlen = (size_t)(scan - vs);
                if (scan < end) scan++;
            } else {
                vs = scan;
                while (scan < end && !h_is_ws(*scan) && *scan != '>')
                    scan++;
                vlen = (size_t)(scan - vs);
            }
            q = scan;
        }
        char* aval = vs ? h_decode_ex(b->pool, vs, vs + vlen, 1,
                                      b->whatwg, NULL)
                        : (char*)"";
        if (aname && aval) {
            /* Merge semantics: a same-named attribute (within one
             * tag or on a later structural one) is IGNORED — the
             * first value wins (13.2.5.3 / "not already present":
             * <body foo=bar><body foo=baz yo=mama> keeps
             * foo=bar, webkit01:17). */
            int dup = 0;
            for (int j = 0; j + 1 < *n; j += 2)
                if (strcmp(attrs[j], aname) == 0) { dup = 1; break; }
            if (dup) {
                h_diag(b, "duplicate-attribute",
                       (size_t)(as - b->input_base),
                       "duplicate attribute '%s' ignored; first value "
                       "wins", aname);
            } else {
                attrs[(*n)++] = aname;
                attrs[(*n)++] = aval;
            }
        }
    }
}

/* Apply stashed structural attributes to a synthesized element.
 * "Not already present" - an attribute the element already has
 * (from an explicit <html ...>/<body ...> tag) is NOT overwritten:
 * the first value wins (13.2.6.3, tests14:4). */
static void h_apply_attrs(HBuilder* b, LeptrisElement e, char** attrs,
                          int n) {
    for (int i = 0; i + 1 < n; i += 2) {
        int have = 0;
        for (LeptrisAttribute a = leptris_element_first_attribute(e); a;
             a = leptris_attribute_next(a)) {
            const char* an = leptris_attribute_get_name(a);
            if (an && strcmp(an, attrs[i]) == 0) {
                have = 1;
                break;
            }
        }
        if (!have)
            leptris_element_add_attribute(
                e, leptris_sv_from_cstr(attrs[i]),
                leptris_sv_from_cstr(attrs[i + 1]), b->pool);
    }
}


/* WHATWG 12.2.6.1: only nodes NOT allowed in table context foster
 * — table-structure elements stay, whitespace-only text stays in
 * the table ("in table text"), comments stay. */
static const HTagInfo h_tag_infos[] = {
    {"a", 1, 0, 0, 0, 0, 0, 0},
    {"annotation-xml", 14, 0, 1, 0, 0, 0, 0},
    {"address", 7, 1, 1, 3, 0, 0, 0x01},
    {"applet", 6, 1, 0, 0, 2, 0, 0},
    {"area", 4, 1, 0, 0, 3, 0, 0},
    {"article", 7, 1, 1, 3, 0, 0, 0x01},
    {"aside", 5, 1, 1, 3, 0, 0, 0x01},
    {"b", 1, 0, 0, 0, 0, 0, 0},
    {"big", 3, 0, 0, 0, 0, 0, 0},
    {"base", 4, 1, 1, 0, 1, 0, 0},
    {"basefont", 8, 1, 1, 0, 1, 0, 0},
    {"bgsound", 7, 1, 1, 0, 1, 0, 0},
    {"blockquote", 10, 1, 1, 3, 0, 0, 0x01},
    {"body", 4, 1, 1, 0, 0, 0, 0},
    {"br", 2, 1, 0, 0, 3, 0, 0},
    {"button", 6, 1, 0, 0, 2, 0, 0},
    {"code", 4, 0, 0, 0, 0, 0, 0},
    {"caption", 7, 1, 1, 0, 0, 0, 0},
    {"center", 6, 1, 1, 1, 0, 0, 0x01},
    {"col", 3, 1, 1, 0, 1, 0, 0},
    {"colgroup", 8, 1, 1, 0, 0, 0, 0},
    {"desc", 4, 0, 1, 0, 0, 0, 0},
    {"dd", 2, 1, 1, 1, 2, 0x04, 0x05},
    {"details", 7, 1, 1, 3, 0, 0, 0x01},
    {"dialog", 6, 1, 1, 3, 0, 0, 0x01},
    {"dir", 3, 1, 1, 3, 0, 0, 0x01},
    {"div", 3, 1, 1, 3, 0, 0, 0x01},
    {"dl", 2, 1, 1, 3, 0, 0, 0x01},
    {"dt", 2, 1, 1, 1, 2, 0x04, 0x05},
    {"em", 2, 0, 0, 0, 0, 0, 0},
    {"embed", 5, 1, 0, 0, 3, 0, 0},
    {"font", 4, 0, 0, 0, 0, 0, 0},
    {"foreignobject", 13, 0, 1, 0, 0, 0, 0},
    {"fieldset", 8, 1, 1, 3, 0, 0, 0x01},
    {"figcaption", 10, 1, 1, 3, 0, 0, 0x01},
    {"figure", 6, 1, 1, 3, 0, 0, 0x01},
    {"footer", 6, 1, 1, 3, 0, 0, 0x01},
    {"form", 4, 1, 1, 3, 0, 0, 0x01},
    {"frame", 5, 1, 1, 0, 1, 0, 0},
    {"frameset", 8, 1, 1, 0, 0, 0, 0},
    {"h1", 2, 1, 1, 3, 0, 0, 0x01},
    {"h2", 2, 1, 1, 3, 0, 0, 0x01},
    {"h3", 2, 1, 1, 3, 0, 0, 0x01},
    {"h4", 2, 1, 1, 3, 0, 0, 0x01},
    {"h5", 2, 1, 1, 3, 0, 0, 0x01},
    {"h6", 2, 1, 1, 3, 0, 0, 0x01},
    {"head", 4, 1, 1, 0, 0, 0, 0},
    {"header", 6, 1, 1, 3, 0, 0, 0x01},
    {"hgroup", 6, 1, 1, 3, 0, 0, 0x01},
    {"hr", 2, 1, 1, 3, 3, 0, 0x41},
    {"html", 4, 1, 1, 0, 0, 0, 0},
    {"i", 1, 0, 0, 0, 0, 0, 0},
    {"iframe", 6, 1, 0, 0, 2, 0, 0},
    {"img", 3, 1, 0, 0, 3, 0, 0},
    {"input", 5, 1, 0, 0, 3, 0, 0},
    {"keygen", 6, 1, 0, 0, 3, 0, 0},
    {"li", 2, 1, 1, 3, 2, 0x02, 0x03},
    {"link", 4, 1, 1, 0, 1, 0, 0},
    {"listing", 7, 1, 1, 1, 2, 0, 0x01},
    {"mi", 2, 0, 1, 0, 0, 0, 0},
    {"mn", 2, 0, 1, 0, 0, 0, 0},
    {"mo", 2, 0, 1, 0, 0, 0, 0},
    {"ms", 2, 0, 1, 0, 0, 0, 0},
    {"mtext", 5, 0, 1, 0, 0, 0, 0},
    {"main", 4, 1, 1, 3, 0, 0, 0x01},
    {"marquee", 7, 1, 0, 0, 2, 0, 0},
    {"menu", 4, 1, 1, 3, 0, 0, 0x01},
    {"meta", 4, 1, 1, 0, 1, 0, 0},
    {"nobr", 4, 0, 0, 0, 0, 0, 0},
    {"nav", 3, 1, 1, 3, 0, 0, 0x01},
    {"noembed", 7, 1, 0, 0, 2, 0, 0},
    {"noframes", 8, 1, 1, 0, 2, 0, 0},
    {"noscript", 8, 1, 0, 0, 0, 0, 0},
    {"object", 6, 1, 0, 0, 2, 0, 0},
    {"ol", 2, 1, 1, 3, 0, 0, 0x01},
    {"option", 6, 0, 0, 0, 0, 0x40, 0x40},
    {"optgroup", 8, 0, 0, 0, 0, 0x80, 0xC0},
    {"p", 1, 1, 1, 3, 0, 0x01, 0x01},
    {"param", 5, 1, 0, 0, 1, 0, 0},
    {"plaintext", 9, 1, 1, 1, 2, 0, 0x01},
    {"pre", 3, 1, 1, 3, 2, 0, 0x01},
    {"rb", 2, 0, 0, 0, 0, 0, 0},
    {"rp", 2, 0, 0, 0, 0, 0, 0},
    {"rt", 2, 0, 0, 0, 0, 0, 0},
    {"rtc", 3, 0, 0, 0, 0, 0, 0},
    {"s", 1, 0, 0, 0, 0, 0, 0},
    {"small", 5, 0, 0, 0, 0, 0, 0},
    {"strike", 6, 0, 0, 0, 0, 0, 0},
    {"strong", 6, 0, 0, 0, 0, 0, 0},
    {"script", 6, 1, 1, 0, 0, 0, 0},
    {"search", 6, 1, 1, 1, 0, 0, 0x01},
    {"section", 7, 1, 1, 3, 0, 0, 0x01},
    {"select", 6, 1, 0, 0, 2, 0, 0x40},
    {"source", 6, 1, 0, 0, 1, 0, 0},
    {"style", 5, 1, 1, 0, 0, 0, 0},
    {"summary", 7, 1, 1, 1, 0, 0, 0x01},
    {"tt", 2, 0, 0, 0, 0, 0, 0},
    {"table", 5, 1, 1, 2, 2, 0, 0x39},
    {"tbody", 5, 1, 1, 0, 0, 0x20, 0x38},
    {"td", 2, 1, 1, 0, 0, 0x08, 0x08},
    {"template", 8, 1, 1, 0, 0, 0, 0},
    {"textarea", 8, 1, 1, 0, 2, 0, 0},
    {"tfoot", 5, 1, 1, 0, 0, 0x20, 0x38},
    {"th", 2, 1, 1, 0, 0, 0x08, 0x08},
    {"thead", 5, 1, 1, 0, 0, 0x20, 0x18},
    {"title", 5, 1, 1, 0, 0, 0, 0},
    {"tr", 2, 1, 1, 0, 0, 0x10, 0x18},
    {"track", 5, 1, 0, 0, 1, 0, 0},
    {"u", 1, 0, 0, 0, 0, 0, 0},
    {"ul", 2, 1, 1, 3, 0, 0, 0x01},
    {"wbr", 3, 1, 0, 0, 3, 0, 0},
    {"xmp", 3, 1, 0, 1, 2, 0, 0},
};

/* bucket[first_char] = start index; bucket[first_char+1] = end */
static const uint8_t h_tag_bucket[27] = {
    0, 7, 16, 21, 29, 31, 40, 40, 51, 55, 55, 56, 59, 68, 73, 77, 81, 81, 85, 96, 108, 110, 110, 111, 112, 112, 112,
};

/* Resolve a (lowercased) tag name's flags; NULL when unknown.
 * strncmp first: it stops at n's terminator, so the n[t->len]
 * terminator probe below only runs when n really has t->len
 * matching bytes (the old n[t->len]-first form read past short
 * names — UB clang exploited under new inlining contexts). */
static const HTagInfo* h_tag_lookup(const char* n) {
    if (!n) return NULL;
    unsigned char c = (unsigned char)n[0];
    if (c < 'a' || c > 'z') return NULL;
    for (int i = h_tag_bucket[c - 'a'];
         i < h_tag_bucket[c - 'a' + 1]; i++) {
        const HTagInfo* t = &h_tag_infos[i];
        if (t->name[1] == n[1] &&
            strncmp(n, t->name, t->len) == 0 &&
            (uint8_t)n[t->len] == 0)
            return t;
    }
    return NULL;
}

#define H_ID_UNKNOWN 255u
static uint8_t h_tag_id(const char* n) {
    const HTagInfo* t = h_tag_lookup(n);
    return t ? (uint8_t)(t - h_tag_infos) : (uint8_t)H_ID_UNKNOWN;
}

static uint8_t h_id_select, h_id_template, h_id_table, h_id_tbody,
    h_id_thead, h_id_tfoot, h_id_tr;

/* Per-id sets for the implied-end / fence walks (#1218 round 2:
 * the walks used to fetch + strcmp the open element's name per
 * stack slot). UNKNOWN ids never match — an unknown tag neither
 * participates in implied ends nor fences a scope walk, matching
 * the string walks they replaced. */
static uint8_t h_id_p, h_id_li, h_id_dd, h_id_dt, h_id_ol, h_id_ul,
    h_id_option, h_id_optgroup, h_id_hr, h_id_td, h_id_th,
    h_id_frameset, h_id_button, h_id_applet, h_id_caption,
    h_id_colgroup, h_id_marquee, h_id_object, h_id_html, h_id_rb,
    h_id_rt, h_id_rp, h_id_rtc, h_id_listing, h_id_plaintext,
    h_id_search;
static uint8_t h_id_textarea, h_id_title, h_id_xmp, h_id_iframe,
    h_id_noembed, h_id_noframes;
static uint8_t h_heading_lut[256], h_ruby_lut[256], h_p_fence_lut[256],
    h_li_fence_lut[256], h_dd_fence_lut[256];
/* #1218 slice 6: the per-name strcmp chains the sampler pinned at
 * ~37% of non-tokenizer time. h_fmt4_lut = the HTML4 formatting
 * set (h_is_formatting's exact 14 names); h_foster_lut = the
 * table-context names h_fosterable keeps in place. UNKNOWN ids
 * are never set — an unknown name fails every membership test,
 * matching the string chains they replace. */
static uint8_t h_fmt4_lut[256], h_foster_lut[256];
static uint8_t h_id_input, h_id_form, h_id_col, h_id_script, h_id_style, h_id_head, h_id_body, h_id_noscript;

static void h_id_luts_init(void) {
    static int done;
    if (done) return;
    done = 1;
    h_id_select = h_tag_id("select");
    h_id_template = h_tag_id("template");
    h_id_table = h_tag_id("table");
    h_id_tbody = h_tag_id("tbody");
    h_id_thead = h_tag_id("thead");
    h_id_tfoot = h_tag_id("tfoot");
    h_id_tr = h_tag_id("tr");
    h_id_p = h_tag_id("p");
    h_id_li = h_tag_id("li");
    h_id_dd = h_tag_id("dd");
    h_id_dt = h_tag_id("dt");
    h_id_ol = h_tag_id("ol");
    h_id_ul = h_tag_id("ul");
    h_id_option = h_tag_id("option");
    h_id_optgroup = h_tag_id("optgroup");
    h_id_hr = h_tag_id("hr");
    h_id_td = h_tag_id("td");
    h_id_th = h_tag_id("th");
    h_id_frameset = h_tag_id("frameset");
    h_id_button = h_tag_id("button");
    h_id_applet = h_tag_id("applet");
    h_id_caption = h_tag_id("caption");
    h_id_colgroup = h_tag_id("colgroup");
    h_id_marquee = h_tag_id("marquee");
    h_id_object = h_tag_id("object");
    h_id_html = h_tag_id("html");
    h_id_rb = h_tag_id("rb");
    h_id_rt = h_tag_id("rt");
    h_id_rp = h_tag_id("rp");
    h_id_rtc = h_tag_id("rtc");
    h_id_listing = h_tag_id("listing");
    h_id_plaintext = h_tag_id("plaintext");
    h_id_search = h_tag_id("search");
    h_id_textarea = h_tag_id("textarea");
    h_id_title = h_tag_id("title");
    h_id_xmp = h_tag_id("xmp");
    h_id_iframe = h_tag_id("iframe");
    h_id_noembed = h_tag_id("noembed");
    h_id_noframes = h_tag_id("noframes");
    h_id_head = h_tag_id("head");
    h_id_body = h_tag_id("body");
    h_id_noscript = h_tag_id("noscript");
    h_id_input = h_tag_id("input");
    h_id_form = h_tag_id("form");
    h_id_col = h_tag_id("col");
    h_id_script = h_tag_id("script");
    h_id_style = h_tag_id("style");
    h_fmt4_lut[h_tag_id("a")] = 1;
    h_fmt4_lut[h_tag_id("b")] = 1;
    h_fmt4_lut[h_tag_id("big")] = 1;
    h_fmt4_lut[h_tag_id("code")] = 1;
    h_fmt4_lut[h_tag_id("em")] = 1;
    h_fmt4_lut[h_tag_id("font")] = 1;
    h_fmt4_lut[h_tag_id("i")] = 1;
    h_fmt4_lut[h_tag_id("nobr")] = 1;
    h_fmt4_lut[h_tag_id("s")] = 1;
    h_fmt4_lut[h_tag_id("small")] = 1;
    h_fmt4_lut[h_tag_id("strike")] = 1;
    h_fmt4_lut[h_tag_id("strong")] = 1;
    h_fmt4_lut[h_tag_id("tt")] = 1;
    h_fmt4_lut[h_tag_id("u")] = 1;
    h_foster_lut[h_tag_id("table")] = 1;
    h_foster_lut[h_tag_id("tbody")] = 1;
    h_foster_lut[h_tag_id("thead")] = 1;
    h_foster_lut[h_tag_id("tfoot")] = 1;
    h_foster_lut[h_tag_id("tr")] = 1;
    h_foster_lut[h_tag_id("td")] = 1;
    h_foster_lut[h_tag_id("th")] = 1;
    h_foster_lut[h_tag_id("caption")] = 1;
    h_foster_lut[h_tag_id("col")] = 1;
    h_foster_lut[h_tag_id("colgroup")] = 1;
    h_foster_lut[h_tag_id("form")] = 1;
    h_foster_lut[h_tag_id("script")] = 1;
    h_foster_lut[h_tag_id("style")] = 1;
    h_foster_lut[h_tag_id("template")] = 1;
    for (int i = 0; i < (int)(sizeof(h_tag_infos) /
                              sizeof(h_tag_infos[0])); i++) {
        uint8_t id = (uint8_t)i;
        const char* n = h_tag_infos[i].name;
        if (n[0] == 'h' && n[1] >= '1' && n[1] <= '6' && n[2] == 0)
            h_heading_lut[id] = 1;
        if (id == h_id_rb || id == h_id_rt || id == h_id_rp ||
            id == h_id_rtc)
            h_ruby_lut[id] = 1;
    }
    h_p_fence_lut[h_id_button] = 1;
    h_p_fence_lut[h_id_applet] = 1;
    h_p_fence_lut[h_id_caption] = 1;
    h_p_fence_lut[h_id_table] = 1;
    h_p_fence_lut[h_id_td] = 1;
    h_p_fence_lut[h_id_th] = 1;
    h_p_fence_lut[h_id_marquee] = 1;
    h_p_fence_lut[h_id_object] = 1;
    h_p_fence_lut[h_id_select] = 1;
    h_p_fence_lut[h_id_template] = 1;
    h_li_fence_lut[h_id_applet] = 1;
    h_li_fence_lut[h_id_caption] = 1;
    h_li_fence_lut[h_id_table] = 1;
    h_li_fence_lut[h_id_td] = 1;
    h_li_fence_lut[h_id_th] = 1;
    h_li_fence_lut[h_id_marquee] = 1;
    h_li_fence_lut[h_id_object] = 1;
    h_li_fence_lut[h_id_template] = 1;
    h_li_fence_lut[h_id_html] = 1;
    h_li_fence_lut[h_id_search] = 1;
    h_dd_fence_lut[h_id_applet] = 1;
    h_dd_fence_lut[h_id_caption] = 1;
    h_dd_fence_lut[h_id_table] = 1;
    h_dd_fence_lut[h_id_td] = 1;
    h_dd_fence_lut[h_id_th] = 1;
    h_dd_fence_lut[h_id_marquee] = 1;
    h_dd_fence_lut[h_id_object] = 1;
    h_dd_fence_lut[h_id_template] = 1;
    h_dd_fence_lut[h_id_button] = 1;
    h_dd_fence_lut[h_id_search] = 1;
    h_dd_fence_lut[h_id_select] = 1;
    h_dd_fence_lut[h_id_html] = 1;
}

static int h_fosterable(HBuilder* b, LeptrisNodeRef n) {
    int ty = leptris_node_get_type(n);
    if (ty == LEPTRIS_NODE_TYPE_COMMENT) return 0;
    if (ty == LEPTRIS_NODE_TYPE_TEXT) {
        const char* t = leptris_text_get_content((LeptrisTextNode*)n);
        if (!t) return 0;
        for (const char* p = t; *p; p++)
            if (*p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
                return 1;
        return 0;   /* whitespace-only stays */
    }
    if (ty != LEPTRIS_NODE_TYPE_ELEMENT) return 0;
    const char* nname = leptris_element_name((LeptrisElement)n);
    /* 13.2.6.4.9: <input type=hidden> in a table is inserted AT
     * the spot - no fostering (tests7:16-20; html5test-com:20's
     * form-over-table keeps it inside the form). */
    uint8_t fid = h_tag_id(nname);
    if (b->input_hidden_tag && fid == h_id_input)
        return 0;
    return !h_foster_lut[fid];
}

/* WHATWG formatting elements (the adoption agency's subject). */
static int h_is_formatting(const char* n) {
    return h_fmt4_lut[h_tag_id(n)];
}

/* Raw-text tokenizer targets. In body they have no dedicated end-tag
 * handler: html5lib's endTagOther walks the stack and reports
 * unexpected-end-tag at the first special node, so every such token
 * reaching the generic walk is stray (the tokenizer consumes the
 * matching terminator when the element is actually open). */
static int h_is_rawtext_name(const char* n) {
    return strcmp(n, "script") == 0 || strcmp(n, "style") == 0 ||
           strcmp(n, "title") == 0 || strcmp(n, "textarea") == 0 ||
           strcmp(n, "xmp") == 0 || strcmp(n, "iframe") == 0 ||
           strcmp(n, "noembed") == 0 || strcmp(n, "noframes") == 0;
}

/* html5lib generateImpliedEndTags set (§13.2.4.5): closing a block
 * or list item may pop these silently; anything else above the
 * target makes the close "too early". */
static int h_is_implied_end_name(const char* n) {
    return strcmp(n, "p") == 0 || strcmp(n, "li") == 0 ||
           strcmp(n, "dd") == 0 || strcmp(n, "dt") == 0 ||
           strcmp(n, "option") == 0 || strcmp(n, "optgroup") == 0 ||
           strcmp(n, "rb") == 0 || strcmp(n, "rt") == 0 ||
           strcmp(n, "rtc") == 0 || strcmp(n, "rp") == 0;
}

/* End tags html5lib implements with endTagBlock / endTagListItem /
 * endTagAppletMarqueeObject — the handlers that raise
 * end-tag-too-early when the target is not the current node after
 * implied-end generation. */
static int h_is_tooearly_target(const char* n) {
    return strcmp(n, "p") == 0 || strcmp(n, "li") == 0 ||
           strcmp(n, "dd") == 0 || strcmp(n, "dt") == 0 ||
           strcmp(n, "applet") == 0 || strcmp(n, "marquee") == 0 ||
           strcmp(n, "object") == 0 ||
           strcmp(n, "address") == 0 || strcmp(n, "article") == 0 ||
           strcmp(n, "aside") == 0 || strcmp(n, "blockquote") == 0 ||
           strcmp(n, "button") == 0 || strcmp(n, "center") == 0 ||
           strcmp(n, "details") == 0 || strcmp(n, "dialog") == 0 ||
           strcmp(n, "dir") == 0 || strcmp(n, "div") == 0 ||
           strcmp(n, "dl") == 0 || strcmp(n, "fieldset") == 0 ||
           strcmp(n, "figcaption") == 0 || strcmp(n, "figure") == 0 ||
           strcmp(n, "footer") == 0 || strcmp(n, "header") == 0 ||
           strcmp(n, "hgroup") == 0 || strcmp(n, "listing") == 0 ||
           strcmp(n, "main") == 0 || strcmp(n, "menu") == 0 ||
           strcmp(n, "nav") == 0 || strcmp(n, "ol") == 0 ||
           strcmp(n, "pre") == 0 || strcmp(n, "section") == 0 ||
           strcmp(n, "summary") == 0 || strcmp(n, "ul") == 0;
}

/* WHATWG "special" category (13.2.4.2) — the adoption agency's
 * furthest-block candidates. */
/* Generated tag classifier (#1218 hot path): one first-char
 * bucket walk replaces the ~78-entry strcmp scans that the
 * sampler pinned at ~21% of WHATWG parse (h_is_special_ww +
 * h_reconstructs). Keep in sync with the WHATWG special and
 * no-formatting sets. */


/* #1218: tag ids + per-id LUTs. The sampler pinned the strcmp
 * scans (h_is_void 18 names, h_clears_frameset_ok 26 names) and
 * the open-stack walks (name fetch + strcmp per element) at the
 * top of WHATWG self-time on table-heavy pages. ids are
 * h_tag_infos indexes, so one first-char bucket walk per start
 * tag serves every later classification of that name. */

/* Implied-end decision on ids: does starting `start_id` close an
 * open element with id `open_id`? Bit-for-bit replacement of the
 * h_closes strcmp chains — the open_grp/closes_grp columns of
 * h_tag_infos encode the same pair sets. */
static int h_closes_ids(uint8_t open_id, uint8_t start_id) {
    if (open_id == H_ID_UNKNOWN || start_id == H_ID_UNKNOWN)
        return 0;
    uint8_t g = h_tag_infos[open_id].open_grp;
    return g && (h_tag_infos[start_id].closes_grp & g);
}

/* h_closes_ww on ids (same pair sets as the string version:
 * headings, table/table, optgroup hr|select, ruby family). */
static int h_closes_ww_ids(uint8_t open_id, uint8_t start_id) {
    if (open_id == H_ID_UNKNOWN || start_id == H_ID_UNKNOWN)
        return 0;
    if (h_heading_lut[open_id] && h_heading_lut[start_id]) return 1;
    if (open_id == h_id_table && start_id == h_id_table) return 1;
    if (open_id == h_id_optgroup &&
        (start_id == h_id_hr || start_id == h_id_select))
        return 1;
    int is_ruby_start = h_ruby_lut[start_id];
    if (is_ruby_start || start_id == h_id_listing ||
        start_id == h_id_plaintext) {
        if (open_id == h_id_p) return 1;
        if (!is_ruby_start) return 0;
        if (open_id == h_id_rb || open_id == h_id_rt ||
            open_id == h_id_rp)
            return 1;
        if (open_id == h_id_rtc)
            return start_id == h_id_rb || start_id == h_id_rtc;
    }
    return 0;
}

static int h_is_void(const char* name) {
    const HTagInfo* t = h_tag_lookup(name);
    return t && (t->fo_void & 1);
}

static int h_is_special_ww(const char* n) {
    const HTagInfo* t = h_tag_lookup(n);
    return t && t->special;
}

#define H_NS_HTML 0
#define H_NS_SVG 1
#define H_NS_MATH 2

/* Foreign integration points (13.2.6 tree construction
 * dispatcher): MathML text integration points (mi/mo/mn/ms/
 * mtext) and HTML integration points (annotation-xml with an
 * HTML encoding, svg foreignObject/desc/title). They terminate
 * every scope walk (13.2.4.2 "in scope" list) and the foreign
 * breakout pop. */
static int h_is_int_point(HBuilder* b, size_t idx) {
    if (b->open_ns[idx] == H_NS_HTML) return 0;
    const char* tn = leptris_element_name(b->open[idx]);
    if (!tn) return 0;
    if (h_ieq_raw(tn, "mi") || h_ieq_raw(tn, "mo") ||
        h_ieq_raw(tn, "mn") || h_ieq_raw(tn, "ms") ||
        h_ieq_raw(tn, "mtext") || h_ieq_raw(tn, "foreignobject") ||
        h_ieq_raw(tn, "desc") || h_ieq_raw(tn, "title"))
        return 1;
    if (h_ieq_raw(tn, "annotation-xml")) {
        for (struct leptris_attribute* a =
                 leptris_element_get_first_attribute(b->open[idx]);
             a; a = leptris_attr_next(a)) {
            const char* cn = attr_cname(a);
            if (cn && strcmp(cn, "encoding") == 0) {
                const char* v = attr_cvalue(a);
                if (h_ieq_raw(v, "text/html") ||
                    h_ieq_raw(v, "application/xhtml+xml"))
                    return 1;
            }
        }
    }
    return 0;
}

static char* h_decode_foreign(LeptrisMemoryPool* pool, const char* s,
                              const char* e, int whatwg,
                              size_t* out_len);

static int h_template_idx(HBuilder* b);

/* The CURRENT insertion point is foreign (and not an HTML
 * integration point): foreign processing rules apply. */
static int h_top_foreign(HBuilder* b) {
    if (b->fctx_active && b->depth <= b->fctx_base) return 1;
    return b->depth > 0 && b->open_ns[b->depth - 1] != H_NS_HTML &&
           !h_is_int_point(b, b->depth - 1);
}

/* Text decode routed by insertion context: foreign content maps
 * NUL -> U+FFFD; body drops it. Integration points (foreignObject,
 * desc, title, MathML text) take BODY rules — they are HTML
 * insertion points. */
static char* h_decode_text(HBuilder* b, const char* s, const char* e,
                           size_t* out_len) {
    char* dec;
    if (h_top_foreign(b))
        dec = h_decode_foreign(b->pool, s, e, b->whatwg, out_len);
    else
        dec = h_decode_body(b->pool, s, e, b->whatwg, out_len);
    /* 13.2.6.4.7: a non-whitespace character token sets
     * frameset-ok to "not ok". Routing through the DECODED value
     * makes the rule context-exact: a dropped in-body NUL is an
     * ignored token (no clear — plain-text-unsafe:2/3), and the
     * U+FFFD it becomes in FOREIGN content is the NULL rule's own
     * token, not an "any other" character (no clear — :19/20);
     * ordinary characters clear everywhere (:21). One home, every
     * flush site. */
    if (dec && b->whatwg && b->frameset_ok && h_template_idx(b) < 0) {
        int foreign = h_top_foreign(b);
        if (foreign) {
            /* A NUL character token in foreign content becomes
             * U+FFFD but is the NULL rule's own token, so it does
             * not clear frameset-ok; whitespace is neutral; any
             * other source character (including a character
             * reference such as &#xFFFD; after a NUL) is an "any
             * other" token and clears frameset-ok (plain-text-
             * unsafe:19-24). */
            for (const char* raw = s; raw < e; raw++) {
                if (*raw == '\0') continue;
                if ((unsigned char)*raw < 0x80 && h_is_ws(*raw))
                    continue;
                b->frameset_ok = 0;
                break;
            }
        } else {
            for (const char* c = dec; *c; c++) {
                if ((unsigned char)*c < 0x80 && h_is_ws(*c))
                    continue;
                b->frameset_ok = 0;
                break;
            }
        }
    }
    return dec;
}

/* Foreign-content text decode (13.2.6.5): a NUL character token
 * is a parse error but STILL becomes U+FFFD in the tree (unlike
 * in-body, where it drops). */
static char* h_decode_foreign(LeptrisMemoryPool* pool, const char* s,
                              const char* e, int whatwg,
                              size_t* out_len) {
    size_t n = 0;
    char* d = h_decode_ex(pool, s, e, 0, whatwg, &n);
    if (!d) return NULL;
    char* out = (char*)leptris_pool_alloc(pool, 3 * n + 1);
    if (!out) return NULL;
    size_t w = 0;
    for (size_t r = 0; r < n; r++) {
        if (d[r] == 0) {
            out[w++] = (char)0xEF;
            out[w++] = (char)0xBF;
            out[w++] = (char)0xBD;
        } else {
            out[w++] = d[r];
        }
    }
    out[w] = 0;
    if (out_len) *out_len = w;
    return out;
}


/* 13.2.5.4.4: start tags that set frameset-ok to false — HTagInfo
 * bit (see h_tag_infos). */
static int h_clears_frameset_ok(const char* n) {
    const HTagInfo* t = h_tag_lookup(n);
    return t && (t->fo_void & 2);
}

/* 13.2.5.4.4 exception: <input> clears frameset-ok UNLESS its type
 * is "hidden" (case-insensitive) - scan the raw tag attributes
 * (webkit01:51: <input type=hidden><frameset> still replaces). */
static int h_input_type_hidden(const char* q, const char* end) {
    while (q < end && *q != '>') {
        while (q < end && h_is_ws(*q)) q++;
        if (q >= end || *q == '>' || *q == '/') break;
        const char* as = q;
        while (q < end && !h_is_ws(*q) && *q != '=' && *q != '>')
            q++;
        size_t alen = (size_t)(q - as);
        int is_type = (alen == 4);
        for (size_t i = 0; is_type && i < 4; i++)
            if (h_lower(as[i]) != "type"[i]) is_type = 0;
        while (q < end && h_is_ws(*q)) q++;
        if (q < end && *q == '=') {
            q++;
            while (q < end && h_is_ws(*q)) q++;
            char quote = 0;
            if (q < end && (*q == '"' || *q == '\'')) {
                quote = *q;
                q++;
            }
            const char* vs = q;
            while (q < end && *q != '>' &&
                   (quote ? *q != quote : !h_is_ws(*q)))
                q++;
            if (is_type) {
                if ((size_t)(q - vs) != 6) return 0;
                static const char hid[] = "hidden";
                for (size_t i = 0; i < 6; i++)
                    if (h_lower(vs[i]) != hid[i]) return 0;
                return 1;
            }
            if (quote && q < end) q++;
        } else if (is_type) {
            return 0;   /* bare type attribute: not hidden */
        }
    }
    return 0;
}

/* Start tags that DO reconstruct the active formatting list
 * before inserting (13.2.6.4.7): everything except the structural
 * head set, the block-level set (they close p instead), the table
 * family, and raw-text elements. */
static int h_reconstructs(const char* n) {
    const HTagInfo* t = h_tag_lookup(n);
    return !(t && t->no_fmt);
}

/* ---- #659 foreign content (WHATWG 12.2.6.5) ---- */

static const char H_SVG_URI[] = "http://www.w3.org/2000/svg";
static const char H_MATH_URI[] = "http://www.w3.org/1998/Math/MathML";

/* HTML breakout tags: a start tag with one of these names (font
 * only with color/face/size — checked by the caller) pops the
 * foreign scope and is reprocessed under HTML rules. */
static int h_is_breakout(const char* n) {
    static const char* const k[] = {
        "b",      "big",   "blockquote", "body", "br",    "center",
        "code",   "dd",    "div",        "dl",   "dt",    "em",
        "embed",  "h1",    "h2",         "h3",   "h4",    "h5",
        "h6",     "head",  "hr",         "i",    "img",   "li",
        "listing", "menu", "meta",       "nobr", "ol",    "p",
        "pre",    "ruby",  "s",          "small", "span", "strong",
        "strike", "sub",   "sup",        "table", "tt",   "u",
        "ul",     "var",   NULL};
    for (int i = 0; k[i]; i++)
        if (strcmp(n, k[i]) == 0) return 1;
    return 0;
}

/* SVG element-name adjustment (lowercased source -> camelCase). */
static const char* h_svg_name(const char* n) {
    static const struct {
        const char *lo, *adj;
    } k[] = {
        {"altglyph", "altGlyph"},
        {"altglyphdef", "altGlyphDef"},
        {"altglyphitem", "altGlyphItem"},
        {"animatecolor", "animateColor"},
        {"animatemotion", "animateMotion"},
        {"animatetransform", "animateTransform"},
        {"clippath", "clipPath"},
        {"feblend", "feBlend"},
        {"fecolormatrix", "feColorMatrix"},
        {"fecomponenttransfer", "feComponentTransfer"},
        {"fecomposite", "feComposite"},
        {"feconvolvematrix", "feConvolveMatrix"},
        {"fediffuselighting", "feDiffuseLighting"},
        {"fedisplacementmap", "feDisplacementMap"},
        {"fedistantlight", "feDistantLight"},
        {"fedropshadow", "feDropShadow"},
        {"feflood", "feFlood"},
        {"fefunca", "feFuncA"},
        {"fefuncb", "feFuncB"},
        {"fefuncg", "feFuncG"},
        {"fefuncr", "feFuncR"},
        {"fegaussianblur", "feGaussianBlur"},
        {"feimage", "feImage"},
        {"femerge", "feMerge"},
        {"femergenode", "feMergeNode"},
        {"femorphology", "feMorphology"},
        {"feoffset", "feOffset"},
        {"fepointlight", "fePointLight"},
        {"fespecularlighting", "feSpecularLighting"},
        {"fespotlight", "feSpotLight"},
        {"fetile", "feTile"},
        {"feturbulence", "feTurbulence"},
        {"foreignobject", "foreignObject"},
        {"glyphref", "glyphRef"},
        {"lineargradient", "linearGradient"},
        {"radialgradient", "radialGradient"},
        {"textpath", "textPath"},
        {NULL, NULL}};
    for (int i = 0; k[i].lo; i++)
        if (strcmp(n, k[i].lo) == 0) return k[i].adj;
    return NULL;
}

/* Attribute-name adjustment (MathML definitionURL + the SVG
 * table); NULL = keep the lowercased source name. */
static const char* h_attr_name(int ns, const char* n) {
    static const struct {
        const char *lo, *adj;
    } k[] = {
        {"attributename", "attributeName"},
        {"attributetype", "attributeType"},
        {"basefrequency", "baseFrequency"},
        {"baseprofile", "baseProfile"},
        {"calcmode", "calcMode"},
        {"clippathunits", "clipPathUnits"},
        {"diffuseconstant", "diffuseConstant"},
        {"edgemode", "edgeMode"},
        {"filterunits", "filterUnits"},
        {"glyphref", "glyphRef"},
        {"gradienttransform", "gradientTransform"},
        {"gradientunits", "gradientUnits"},
        {"kernelmatrix", "kernelMatrix"},
        {"kernelunitlength", "kernelUnitLength"},
        {"keypoints", "keyPoints"},
        {"keysplines", "keySplines"},
        {"keytimes", "keyTimes"},
        {"lengthadjust", "lengthAdjust"},
        {"limitingconeangle", "limitingConeAngle"},
        {"markerheight", "markerHeight"},
        {"markerunits", "markerUnits"},
        {"markerwidth", "markerWidth"},
        {"maskcontentunits", "maskContentUnits"},
        {"maskunits", "maskUnits"},
        {"numoctaves", "numOctaves"},
        {"pathlength", "pathLength"},
        {"patterncontentunits", "patternContentUnits"},
        {"patterntransform", "patternTransform"},
        {"patternunits", "patternUnits"},
        {"pointsatx", "pointsAtX"},
        {"pointsaty", "pointsAtY"},
        {"pointsatz", "pointsAtZ"},
        {"preservealpha", "preserveAlpha"},
        {"preserveaspectratio", "preserveAspectRatio"},
        {"primitiveunits", "primitiveUnits"},
        {"refx", "refX"},
        {"refy", "refY"},
        {"repeatcount", "repeatCount"},
        {"repeatdur", "repeatDur"},
        {"requiredextensions", "requiredExtensions"},
        {"requiredfeatures", "requiredFeatures"},
        {"specularconstant", "specularConstant"},
        {"specularexponent", "specularExponent"},
        {"spreadmethod", "spreadMethod"},
        {"startoffset", "startOffset"},
        {"stddeviation", "stdDeviation"},
        {"stitchtiles", "stitchTiles"},
        {"surfacescale", "surfaceScale"},
        {"systemlanguage", "systemLanguage"},
        {"tablevalues", "tableValues"},
        {"targetx", "targetX"},
        {"targety", "targetY"},
        {"textlength", "textLength"},
        {"viewbox", "viewBox"},
        {"viewtarget", "viewTarget"},
        {"xchannelselector", "xChannelSelector"},
        {"ychannelselector", "yChannelSelector"},
        {"zoomandpan", "zoomAndPan"},
        {NULL, NULL}};
    if (ns == H_NS_MATH)
        return strcmp(n, "definitionurl") == 0 ? "definitionURL" : NULL;
    if (ns != H_NS_SVG) return NULL;
    for (int i = 0; k[i].lo; i++)
        if (strcmp(n, k[i].lo) == 0) return k[i].adj;
    return NULL;
}

/* Namespace a start tag with this name lands in, given the open
 * stack: integration points resume HTML rules (12.2.6.5); math
 * text-integration keeps mglyph/malignmark MathML. */
static int h_start_ns(HBuilder* b, const char* name) {
    if (b->fctx_active && b->depth <= b->fctx_base) {
        if (strcmp(name, "svg") == 0) return H_NS_SVG;
        if (strcmp(name, "math") == 0) return H_NS_MATH;
        return b->fctx_ns;
    }
    if (b->depth == 0) return H_NS_HTML;
    /* svg/math starts are namespace ROOTS wherever they appear
     * (13.2.6.5 any-other-start-tag): <svg> inside a MathML
     * subtree opens an SVG subtree, not a MathML child
     * (tests10:52-54, tests12:1-2). */
    if (strcmp(name, "svg") == 0) return H_NS_SVG;
    if (strcmp(name, "math") == 0) return H_NS_MATH;
    int top = b->open_ns[b->depth - 1];
    if (top == H_NS_HTML) return H_NS_HTML;
    const char* tn = leptris_element_name(b->open[b->depth - 1]);
    if (top == H_NS_MATH) {
        if (h_ieq_raw(tn, "mi") || h_ieq_raw(tn, "mo") ||
            h_ieq_raw(tn, "mn") || h_ieq_raw(tn, "ms") ||
            h_ieq_raw(tn, "mtext")) {
            if (strcmp(name, "mglyph") == 0 ||
                strcmp(name, "malignmark") == 0)
                return H_NS_MATH;
            return H_NS_HTML;   /* MathML text integration point */
        }
        if (h_ieq_raw(tn, "annotation-xml")) {
            /* HTML integration point iff encoding=text/html or
             * application/xhtml+xml (case-insensitive). */
            for (struct leptris_attribute* a =
                     leptris_element_get_first_attribute(
                         b->open[b->depth - 1]);
                 a; a = leptris_attr_next(a)) {
                const char* cn = attr_cname(a);
                if (cn && strcmp(cn, "encoding") == 0) {
                    const char* v = attr_cvalue(a);
                    if (h_ieq_raw(v, "text/html") ||
                        h_ieq_raw(v, "application/xhtml+xml"))
                        return H_NS_HTML;
                }
            }
            return H_NS_MATH;
        }
        return H_NS_MATH;
    }
    /* h_ieq_raw's second arg is lowercase by convention — the
     * stored SVG name is camelCase (foreignObject). */
    if (h_ieq_raw(tn, "foreignobject") || h_ieq_raw(tn, "desc") ||
        h_ieq_raw(tn, "title"))
        return H_NS_HTML;   /* SVG HTML integration points */
    return H_NS_SVG;
}

/* Namespace of the CURRENT insertion point (text/CDATA routing):
 * foreign iff the top is foreign and not an integration point. */
static int h_cur_ns(HBuilder* b) {
    return h_start_ns(b, "");
}

/* An open <select> swallows svg/math start tags (in-select mode
 * ignores unknown start tags; the html4 entry keeps libxml2's
 * keep-everything shape). #1218: open_id integer walk. */
static int h_in_select(HBuilder* b) {
    h_id_luts_init();
    for (size_t i = b->depth; i > 0; i--)
        if (b->open_id[i - 1] == h_id_select) return 1;
    return 0;
}

/* #659: index of the nearest open <template> on the stack, or
 * -1. The in-template insertion rules fence on it. */
static int h_template_idx(HBuilder* b) {
    h_id_luts_init();
    for (size_t i = b->depth; i > 0; i--)
        if (b->open_id[i - 1] == h_id_template) return (int)(i - 1);
    return -1;
}

/* #659 per-template insertion modes (13.2.6.4.10): the saved mode a
 * template re-enters at content level, indexed by its open-stack
 * index. Drives wrap/drop for table-context start tokens arriving
 * with the template on top of the stack. The transitions mirror
 * the WHATWG reprocess chains (verified against gumbo's
 * handle_in_template/in_table_body/in_row): fresh templates open
 * rows/cells/sections BARE; after an explicit row closes (mode
 * in-table-body) a cell gets an implied tr; after a section closes
 * (mode in-table) a row gets its implied tbody; rows/sections with
 * nothing in table scope DROP (stray tokens in row/body context). */
#define H_TPLM_TEMPLATE 0u
#define H_TPLM_IN_TABLE 1u
#define H_TPLM_IN_TBODY 2u
#define H_TPLM_IN_ROW   3u
#define H_TPLM_IN_CGROUP 4u
#define H_TPLM_IN_BODY  5u

/* Actions for a table-context start token at template content.
 * h_tmpl_content_start advances the template's mode and returns:
 *  0 = open bare (no wrapper synthesis)
 *  1 = DROP the token entirely
 *  2 = open an implied tr first
 *  3 = open an implied tbody first
 *  4 = open implied tbody + tr
 *  5 = not template-governed (ordinary open) */
static int h_tmpl_content_start(HBuilder* b, const char* name) {
    int ti = (int)b->depth - 1; /* caller checked: top is template */
    if (strcmp(name, "template") == 0) return 5; /* head rules own it */
    int is_row = strcmp(name, "tr") == 0;
    int is_cell = strcmp(name, "td") == 0 || strcmp(name, "th") == 0;
    int is_col = strcmp(name, "col") == 0;
    int is_group = strcmp(name, "caption") == 0 ||
                   strcmp(name, "colgroup") == 0 ||
                   strcmp(name, "tbody") == 0 ||
                   strcmp(name, "thead") == 0 ||
                   strcmp(name, "tfoot") == 0;
    /* 13.2.6.4.10 anything-else -> in-body: frame start tags are
     * ignored outright there, and frameset tokens vanish inside a
     * template (html5lib template.dat:41/67/93). */
    if (strcmp(name, "frame") == 0 || strcmp(name, "frameset") == 0)
        return 1;
    if (!is_row && !is_cell && !is_col && !is_group) {
        if (b->tmpl_mode[ti] == H_TPLM_TEMPLATE) {
            /* 13.2.6.4.10: head-family tokens (base/basefont/bgsound/
             * link/meta/noframes/script/style/title) process via
             * "in head" rules and leave the mode untouched; any
             * other start tag pushes in-body. */
            if (strcmp(name, "base") != 0 &&
                strcmp(name, "basefont") != 0 &&
                strcmp(name, "bgsound") != 0 &&
                strcmp(name, "link") != 0 &&
                strcmp(name, "meta") != 0 &&
                strcmp(name, "noframes") != 0 &&
                strcmp(name, "script") != 0 &&
                strcmp(name, "style") != 0 &&
                strcmp(name, "title") != 0)
                b->tmpl_mode[ti] = H_TPLM_IN_BODY;
        }
        /* in-column-group: non-table tokens are ignored too
         * (gumbo handle_in_column_group; template.dat:74). */
        if (b->tmpl_mode[ti] == H_TPLM_IN_CGROUP) return 1;
        return 5;
    }
    unsigned char m = b->tmpl_mode[ti];
    switch (m) {
    case H_TPLM_TEMPLATE:
        if (is_group) b->tmpl_mode[ti] = H_TPLM_IN_TABLE;
        else if (is_col) b->tmpl_mode[ti] = H_TPLM_IN_CGROUP;
        else if (is_row) b->tmpl_mode[ti] = H_TPLM_IN_TBODY;
        else b->tmpl_mode[ti] = H_TPLM_IN_ROW;
        return 0;
    case H_TPLM_IN_TABLE:
        if (is_row) { b->tmpl_mode[ti] = H_TPLM_IN_TBODY; return 3; }
        if (is_cell) { b->tmpl_mode[ti] = H_TPLM_IN_ROW; return 4; }
        if (is_col) b->tmpl_mode[ti] = H_TPLM_IN_CGROUP;
        return 0;
    case H_TPLM_IN_TBODY:
        if (is_cell) { b->tmpl_mode[ti] = H_TPLM_IN_ROW; return 2; }
        if (is_group) return 1; /* no open section in table scope */
        if (is_col) { b->tmpl_mode[ti] = H_TPLM_IN_CGROUP; return 0; }
        return 0; /* another row, bare */
    case H_TPLM_IN_ROW:
        if (is_cell) return 0; /* cell in the virtual row context */
        return 1; /* row/group/col with no tr in table scope */
    case H_TPLM_IN_CGROUP:
        /* gumbo handle_in_column_group: with the template as
         * current node (not a colgroup), every token but a col
         * start is a parse error and ignored (template.dat:71-78). */
        if (is_col) return 0;
        return 1;
        default: /* H_TPLM_IN_BODY: stray table tags drop */
        return 1;
    }
}


/* font breaks out of foreign content only when it carries a
 * color/face/size attribute — peek the raw tag span [q, '>')
 * without consuming. */
static int h_font_break(const char* q, const char* end) {
    while (q < end && *q != '>') {
        while (q < end && (h_is_ws(*q) || *q == '/')) q++;
        const char* as = q;
        while (q < end && h_attrname_lut[(unsigned char)*q]) q++;
        size_t alen = (size_t)(q - as);
        if (alen == 5 &&
            (memcmp(as, "color", 5) == 0 ||
             memcmp(as, "COLOR", 5) == 0))
            return 1;
        if (alen == 4 &&
            (memcmp(as, "face", 4) == 0 || memcmp(as, "FACE", 4) == 0))
            return 1;
        if (alen == 4 &&
            (memcmp(as, "size", 4) == 0 || memcmp(as, "SIZE", 4) == 0))
            return 1;
        /* Skip any value. */
        const char* scan = q;
        while (scan < end && h_is_ws(*scan)) scan++;
        if (scan < end && *scan == '=') {
            scan++;
            while (scan < end && h_is_ws(*scan)) scan++;
            if (scan < end && (*scan == '\'' || *scan == '"')) {
                char quote = *scan++;
                while (scan < end && *scan != quote) scan++;
                if (scan < end) scan++;
            } else {
                while (scan < end && !h_is_ws(*scan) && *scan != '>')
                    scan++;
            }
            q = scan;
        }
    }
    return 0;
}

static int h_is_table_context(LeptrisElement e) {
    const char* n = e ? leptris_element_name(e) : NULL;
    return h_ieq_raw(n, "table") || h_ieq_raw(n, "tbody") ||
           h_ieq_raw(n, "thead") || h_ieq_raw(n, "tfoot") ||
           h_ieq_raw(n, "tr");
}

/* #1218: stack-slot flavor — integer compare on the push-time id
 * (identical membership: ids were resolved from the same stored
 * lowercase names). */
static int h_id_table_ctx(uint8_t id) {
    h_id_luts_init();
    return id == h_id_table || id == h_id_tbody ||
           id == h_id_thead || id == h_id_tfoot || id == h_id_tr;
}

/* Unlink n from EVERY chain that currently holds it. A fostered node
 * was just appended into the table subtree: splicing it before the
 * table without removing those links left it reachable from two
 * chains at once, and the sibling walk could loop back into the
 * nodes it came from - the whole tree walker (count, serialize)
 * circled a handful of nodes hundreds of millions of times (#2096).
 * The open stack bounds the search; repeat until no chain holds the
 * node, so a previously double-linked node heals too. */
static void h_chain_unlink(HBuilder* b, LeptrisNodeRef n) {
    if (!n) return;
    int found = 1;
    while (found) {
        found = 0;
        for (size_t i = b->depth; i-- > 0;) {
            LeptrisElement p = b->open[i];
            LeptrisNodeRef first = leptris_node_first_child_internal(
                (LeptrisNode*)p);
            if (first == n) {
                leptris_elem_set_first_child(
                    p, leptris_node_get_next_sibling(n));
                if (leptris_node_get_type(n) ==
                    LEPTRIS_NODE_TYPE_ELEMENT)
                    elem_child_count_dec(p);
                found = 1;
                break;
            }
            LeptrisNodeRef prev = first;
            while (prev) {
                LeptrisNodeRef nx =
                    leptris_node_get_next_sibling(prev);
                if (nx == n) {
                    leptris_node_set_next_sibling(
                        prev, leptris_node_get_next_sibling(n));
                    if (leptris_node_get_type(n) ==
                        LEPTRIS_NODE_TYPE_ELEMENT)
                        elem_child_count_dec(p);
                    found = 1;
                    break;
                }
                prev = nx;
            }
            if (found) break;
        }
        if (!found && b->top_head) {
            if (b->top_head == n) {
                b->top_head = leptris_node_get_next_sibling(n);
                found = 1;
            } else {
                LeptrisNodeRef prev = b->top_head;
                while (prev) {
                    LeptrisNodeRef nx =
                        leptris_node_get_next_sibling(prev);
                    if (nx == n) {
                        leptris_node_set_next_sibling(
                            prev, leptris_node_get_next_sibling(n));
                        found = 1;
                        break;
                    }
                    prev = nx;
                }
            }
        }
    }
}

/* Insert n into parent's child chain BEFORE `before`. Same surgery
 * pattern as the head-content lift (first_child + sibling links +
 * element child_count). */
static void h_insert_before(HBuilder* b, LeptrisElement parent,
                            LeptrisElement before, LeptrisNodeRef n) {
    LeptrisNodeRef first = leptris_node_first_child_internal(
        (LeptrisNode*)parent);
    if (first == (LeptrisNodeRef)before) {
        leptris_elem_set_first_child(parent, (LeptrisNodeRef)n);
    } else {
        LeptrisNodeRef prev = first;
        while (prev) {
            LeptrisNodeRef nx = leptris_node_get_next_sibling(prev);
            if (nx == (LeptrisNodeRef)before) break;
            prev = nx;
        }
        if (prev) leptris_node_set_next_sibling(prev, n);
        else { /* before not in chain (shouldn't happen): fall back
                * to a plain append. */
            leptris_element_append_child_internal_doc(parent, n, b->doc);
            return;
        }
    }
    leptris_node_set_next_sibling(n, (LeptrisNodeRef)before);
    if (leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_ELEMENT) {
        elem_child_count_inc(parent);
        leptris_elem_set_parent((LeptrisElement)n, parent);
    } else if (leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT) {
        leptris_textnode_set_parent((LeptrisTextNode*)n, parent);
    }
}

/* O(1) append for open-stack parents (#1225): route through the
 * builder's per-slot tail. Non-open parents fall back to the
 * shared internal (whose tail cache + walk still apply). The hint
 * is validated inside leptris_element_append_child_tail, so any
 * stale slot is silently ignored — correctness never depends on
 * the bookkeeping. */
static void hb_put(HBuilder* b, LeptrisElement parent, LeptrisNodeRef n) {
    for (size_t i = b->depth; i-- > 0;) {
        if (b->open[i] == parent) {
            leptris_element_append_child_tail(parent, n, b->doc,
                                              b->open_tail[i]);
            b->open_tail[i] = n;
            return;
        }
    }
    leptris_element_append_child_internal_doc(parent, n, b->doc);
}

static void h_append(HBuilder* b, LeptrisNodeRef n) {
    /* "in frameset" (13.2.6.4.18): non-whitespace text is IGNORED
     * with a frameset open ANYWHERE on top; whitespace inserts
     * into the frameset (tests2:6/7: "  test" keeps only "  ").
     * noframes content is raw text, never reaching here. */
    if (b->whatwg && b->depth > 0 &&
        leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT &&
        b->open_id[b->depth - 1] == h_id_frameset) {
        const char* t = leptris_text_node_get_content(n);
        int ws = 1;
        if (t)
            for (const char* q = t; *q; q++)
                if (*q != ' ' && *q != '\t' && *q != '\n' &&
                    *q != '\r') { ws = 0; break; }
        if (!ws) {
            /* Every whitespace character inserts, every
             * non-whitespace one drops (tests2:7: " te st" ->
             * "  "). Filter in place, like after-frameset. */
            char* o = (char*)t;
            char* w2 = o;
            for (const char* r = t; *r; r++)
                if (*r == ' ' || *r == '\t' || *r == '\n' ||
                    *r == '\r') *w2++ = *r;
            if (w2 == o) return;
            *w2 = '\0';
            ((LeptrisTextNode*)n)->content_len =
                (size_t)(w2 - o);
        }
    }
    /* "after frameset": non-whitespace text drops; whitespace
     * stays an html child (13.2.6.4.19, tests6:8). Only at top
     * level. */
    if (b->whatwg && b->after_frameset && b->depth == 0 &&
        leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT) {
        const char* t = leptris_text_node_get_content(n);
        int ws = 1;
        if (t)
            for (const char* q = t; *q; q++)
                if (*q != ' ' && *q != '\t' && *q != '\n' &&
                    *q != '\r') { ws = 0; break; }
        if (!ws) {
            /* AfterFrameset/AfterAfterFrameset processCharacters
             * both report and DROP the run (no phase switch). */
            if (b->after_html)
                h_diag(b, "expected-eof-but-got-char",
                       b->err_line_memo_off,
                       "characters after </html> in the frameset phase");
            else
                h_diag(b, "unexpected-char-after-frameset",
                       b->err_line_memo_off,
                       "characters after </frameset>");
            /* Every whitespace character inserts, every
             * non-whitespace one drops (tests2:7: " te st" ->
             * "  "). Filter in place, like after-frameset. */
            char* o = (char*)t;
            char* w2 = o;
            for (const char* r = t; *r; r++)
                if (*r == ' ' || *r == '\t' || *r == '\n' ||
                    *r == '\r') *w2++ = *r;
            if (w2 == o) return;
            *w2 = '\0';
            ((LeptrisTextNode*)n)->content_len =
                (size_t)(w2 - o);
        }
    }
    if (b->whatwg && (b->after_body || b->after_html) &&
        leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT) {
        const char* tt = leptris_text_node_get_content(n);
        int nonws = 0;
        if (tt)
            for (const char* q = tt; *q; q++)
                if (*q != ' ' && *q != '\t' && *q != '\n' &&
                    *q != '\r') { nonws = 1; break; }
        if (nonws) {
            b->after_body_done = 1;
            /* AfterAfterBody/AfterAfterFrameset processCharacters
             * report expected-eof-but-got-char; AfterBody reports
             * unexpected-char-after-body (tests2:55, tests19:41).
             * AfterAfterBody then switches to in-body and inserts
             * the run — clear the phase flags so later comments are
             * body content, not document epilog. */
            if (b->after_html) {
                h_diag(b, "expected-eof-but-got-char",
                       b->err_line_memo_off,
                       "characters after </html>");
            } else
                h_diag(b, "unexpected-char-after-body",
                       b->err_line_memo_off,
                       "characters after </body>");
        }
    }
    /* Doc-start mixed run: the ws prefix is "before html"
     * whitespace and drops (doctype01:31, tests19:79). Tightest
     * gate: document level, NOTHING appended yet, no head/body
     * phase, and the run has a non-ws tail. */
    if (b->whatwg && !b->head_tag_seen && !b->head_end_seen &&
        !b->body_seen && !b->frameset && !b->after_body &&
        !b->after_html &&
        (b->depth == 0
             ? !b->top_head
             : (b->depth == 1 && b->open[0] &&
                b->open_id[0] == h_id_html &&
                !leptris_node_first_child(
                    (LeptrisNodeRef)b->open[0]))) &&
        leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT) {
        const char* t9 = leptris_text_node_get_content(n);
        size_t w9 = 0;
        if (t9)
            while (t9[w9] == ' ' || t9[w9] == '\t' ||
                   t9[w9] == '\n' || t9[w9] == '\r')
                w9++;
        if (t9 && w9 && t9[w9]) {
            LeptrisTextNode* tn9 = (LeptrisTextNode*)n;
            leptris_textnode_set_content_ptr_doc(
                tn9, t9 + w9, (size_t)(tn9->content_len - w9), b->doc);
            tn9->content_len -= w9;
        } else if (t9 && w9 && !t9[w9]) {
            return;   /* pure before-head ws: dropped (tests7:7) */
        }
    }
    if (b->whatwg && !b->left_initial &&
        leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT) {
        int nonws = 0;
        const char* t = leptris_text_node_get_content(n);
        if (t)
            for (const char* q = t; *q; q++)
                if (*q != ' ' && *q != '\t' && *q != '\n' &&
                    *q != '\r') {
                    nonws = 1;
                    break;
                }
        if (nonws) {
            b->left_initial = 1;
        } else {
            /* "before html" whitespace is ignored (13.2.6.2.1,
             * tests2:50) — no document-level text node. */
            return;
        }
    }
    /* #659 in-column-group on a template current node: only col
     * starts live there; every other token, non-whitespace text
     * included, is a parse error and ignored (gumbo
     * handle_in_column_group; html5lib template.dat:76). */
    if (b->whatwg && b->depth > 0 &&
        leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT &&
        b->tmpl_mode[b->depth - 1] == H_TPLM_IN_CGROUP &&
        b->open_id[b->depth - 1] == h_id_template) {
        const char* ht = leptris_text_node_get_content(n);
        int nonws = 0;
        if (ht)
            for (const char* hq = ht; *hq; hq++)
                if (*hq != ' ' && *hq != '\t' &&
                    *hq != '\n' && *hq != '\r') {
                    nonws = 1;
                    break;
                }
        if (nonws) return;
    }
    /* 13.2.6.4.5 "in head noscript": non-whitespace character
     * tokens exit the noscript and imply the body (noscript01:17,
     * tests18:5). */
    if (b->whatwg && b->depth > 0 &&
        leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT &&
        h_in_head_noscript(b)) {
        const char* nt = leptris_text_node_get_content(n);
        int ws_n = 1;
        if (nt)
            for (const char* nq = nt; *nq; nq++)
                if (!h_is_ws(*nq)) { ws_n = 0; break; }
        if (!ws_n) b->depth--;
    }
    /* 13.2.6.4.13 "in column group": non-whitespace text pops
     * the colgroup and reprocesses in table - the in-table rules
     * then foster it before the table (tables01:4). A MIXED run
     * splits: the ws prefix stays colgroup text, the tail
     * fosters (domjs-unsafe:37). */
    if (b->whatwg && b->depth > 0 &&
        leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT &&
        b->open_ns[b->depth - 1] == H_NS_HTML &&
        b->open_id[b->depth - 1] == h_id_colgroup &&
        h_fosterable(b, n)) {
        const char* ct = leptris_text_node_get_content(n);
        size_t cw = 0;
        if (ct)
            while (ct[cw] == ' ' || ct[cw] == '\t' ||
                   ct[cw] == '\n' || ct[cw] == '\r')
                cw++;
        if (ct && ct[cw] && cw > 0) {
            LeptrisTextNode* tail =
                leptris_text_create(ct + cw, strlen(ct + cw),
                                    b->pool, b->doc);
            ((char*)ct)[cw] = '\0';
            ((LeptrisTextNode*)n)->content_len = cw;
            leptris_element_append_child_internal_doc(
                b->open[b->depth - 1], n, b->doc);
            b->depth--;
            if (tail) h_append(b, (LeptrisNodeRef)tail);
            return;
        }
        b->depth--;
    }

    if (b->depth > 0) {
        LeptrisElement top = b->open[b->depth - 1];
        /* 13.2.6.4.11: a <form> inside a table keeps the "in
         * table" insertion mode - ordinary content still
         * fosters, hidden inputs insert at spot
         * (html5test-com:20). */
        int tbl_ctx = h_id_table_ctx(b->open_id[b->depth - 1]);
        if (!tbl_ctx && b->depth >= 2 &&
            b->open_ns[b->depth - 1] == H_NS_HTML &&
            b->open_id[b->depth - 1] == h_id_form &&
            b->open_ns[b->depth - 2] == H_NS_HTML &&
            b->open_id[b->depth - 2] == h_id_table)
            tbl_ctx = 1;
        /* InTable startTagInput with type=hidden: html5lib reports
         * unexpected-hidden-input-in-table and inserts AT the spot
         * (no fostering — h_fosterable exempts it, tests7:16-20). */
        if (b->whatwg_foster && tbl_ctx && b->input_hidden_tag &&
            leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_ELEMENT &&
            h_tag_id(leptris_element_name((LeptrisElement)n)) ==
                h_id_input) {
            h_diag(b, "unexpected-hidden-input-in-table",
                   b->err_line_memo_off,
                   "hidden input inserted in table context");
        }
        /* Template content whose last node is a table-context
         * element inserts text as that node's sibling (the template
         * flavor of foster parenting). html5lib still reports the
         * foster (template.dat:112: <template><tr>…</tr>a). */
        if (b->whatwg && b->whatwg_foster &&
            leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT &&
            b->depth > 0 &&
            b->open_id[b->depth - 1] == h_id_template) {
            const char* tc = leptris_text_node_get_content(n);
            int nonws = 0;
            if (tc)
                for (const char* w = tc; *w; w++)
                    if (*w != ' ' && *w != '\t' && *w != '\n' &&
                        *w != '\r') { nonws = 1; break; }
            LeptrisNodeRef last = leptris_node_last_child_internal(
                (LeptrisNode*)b->open[b->depth - 1]);
            if (nonws && last &&
                leptris_node_get_type(last) ==
                    LEPTRIS_NODE_TYPE_ELEMENT &&
                h_is_table_context((LeptrisElement)last))
                h_diag(b, "foster-parenting-character",
                       b->err_line_memo_off,
                       "text fostered in template table content");
        }
        /* #659 foster (WHATWG only): text/elements in table context
         * go before the nearest open table in ITS parent. */
        if (b->whatwg_foster && tbl_ctx && h_fosterable(b, n)) {
            /* #1771: the corpus verdicts name the foster by node
             * kind (foster-parenting-character / -start-tag). The
             * position rides the line memo — h_append has no token
             * offset, and the verdict gate compares codes only. */
            h_diag(b,
                   leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_TEXT
                       ? "foster-parenting-character"
                       : "foster-parenting-start-tag",
                   b->err_line_memo_off,
                   "node fostered out of the table context");
            int ti = (int)b->depth - 1;
            /* Foster-parent table search is fenced by an open
             * template: a table outside the template content is
             * not the foster parent (template.dat:52: div inside
             * template content after tr stays in the template). */
            while (ti >= 0 && !h_ieq_raw(
                       leptris_element_name(b->open[ti]), "table") &&
                   b->open_id[ti] != h_id_template)
                ti--;
            if (ti >= 0 && b->open_id[ti] == h_id_template)
                ti = -1;
            if (ti < 0) {
                /* No table in scope (template content): foster to
                 * the OUTERMOST table-context element's level -
                 * the node becomes a following sibling of the
                 * row/section (13.2.1.2.4's html fallback;
                 * template.dat:45/91: <tr><div> and <tbody><select>
                 * end up as content siblings). */
                int oi = -1;
                int tmpl_lo = h_template_idx(b);
                int k_lo = tmpl_lo >= 0 ? tmpl_lo + 1 : 0;
                for (int k = (int)b->depth - 1; k >= k_lo; k--)
                    if (b->open_ns[k] == H_NS_HTML &&
                        h_id_table_ctx(b->open_id[k])) {
                        oi = k;
                    }
                if (oi >= 0) {
                    LeptrisElement tc = b->open[oi];
                    h_chain_unlink(b, n);
                    LeptrisNodeRef nxt =
                        leptris_node_get_next_sibling(
                            (LeptrisNodeRef)tc);
                    while (nxt &&
                           leptris_node_get_type(nxt) ==
                               LEPTRIS_NODE_TYPE_ELEMENT &&
                           h_is_table_context((LeptrisElement)nxt))
                        nxt = leptris_node_get_next_sibling(nxt);
                    leptris_node_set_next_sibling(n, nxt);
                    if (nxt) {
                        LeptrisNodeRef pv =
                            leptris_node_get_next_sibling(
                                (LeptrisNodeRef)tc);
                        LeptrisNodeRef last2 = (LeptrisNodeRef)tc;
                        while (last2 && last2 != nxt)
                            last2 = leptris_node_get_next_sibling(
                                last2);
                        if (last2)
                            leptris_node_set_next_sibling(
                                (LeptrisNodeRef)tc, n);
                    } else {
                        leptris_node_set_next_sibling(
                            (LeptrisNodeRef)tc, n);
                    }
                    {
                        LeptrisElement npar = leptris_node_parent_inline(
                            (LeptrisNode*)tc);
                        if (leptris_node_get_type(n) ==
                            LEPTRIS_NODE_TYPE_ELEMENT)
                            leptris_elem_set_parent(
                                (LeptrisElement)n, npar);
                        else if (leptris_node_get_type(n) ==
                                 LEPTRIS_NODE_TYPE_TEXT)
                            leptris_textnode_set_parent(
                                (LeptrisTextNode*)n, npar);
                    }
                    b->depth = (size_t)oi;
                    return;
                }
            }
            if (ti >= 1) {
                LeptrisElement table = b->open[ti];
                LeptrisElement tparent = b->open[ti - 1];
                h_chain_unlink(b, n);
                h_insert_before(b, tparent, table, n);
                return;
            }
            if (ti == 0) {
                /* Table sits directly on the top chain — splice n
                 * into the chain BEFORE the table node. */
                LeptrisElement table = b->open[0];
                h_chain_unlink(b, n);
                if (b->top_head == (LeptrisNodeRef)table) {
                    leptris_node_set_next_sibling(
                        n, b->top_head);
                    b->top_head = n;
                } else {
                    LeptrisNodeRef prev = b->top_head;
                    while (prev) {
                        LeptrisNodeRef nx =
                            leptris_node_get_next_sibling(prev);
                        if (nx == (LeptrisNodeRef)table) break;
                        prev = nx;
                    }
                    if (prev) {
                        leptris_node_set_next_sibling(prev, n);
                        leptris_node_set_next_sibling(
                            n, (LeptrisNodeRef)table);
                    }
                }
                if (leptris_node_get_type(n) == LEPTRIS_NODE_TYPE_ELEMENT)
                    leptris_elem_set_parent((LeptrisElement)n, NULL);
                else if (leptris_node_get_type(n) ==
                         LEPTRIS_NODE_TYPE_TEXT)
                    leptris_textnode_set_parent((LeptrisTextNode*)n,
                                                NULL);
                return;
            }
        }
        hb_put(b, top, n);
    } else {
        h_top_append(b, n);
    }
}

/* Place a comment-like misc node (comment or PI) according to the
 * WHATWG insertion phase. PI tokens follow the same document-position
 * rules as comments (prolog / in head / after head / after body /
 * after html); callers already set owner_doc. */
static void h_place_misc_node(HBuilder* b, LeptrisNodeRef n) {
    if (b->whatwg && !b->left_initial) {
        /* Initial mode: a Document-level child (the prolog
         * chain), exactly like a leading <!-- comment. */
        if (b->prolog_tail)
            leptris_node_set_next_sibling(b->prolog_tail, n);
        else
            b->prolog_head = n;
        b->prolog_tail = n;
        return;
    }
    if (b->after_body && !b->after_body_done && b->after_html) {
        /* Past </html>: a DOCUMENT epilog node. */
        if (!b->epilog_first)
            b->epilog_first = n;
        else
            leptris_node_set_next_sibling(b->epilog_last, n);
        b->epilog_last = n;
    } else if (b->after_body && b->after_body_done) {
        /* In-body mode restored by non-ws text: body content. */
        b->ab_body_last = n;
        h_append(b, n);
    } else if (b->after_body && !b->after_body_done &&
               b->depth > 0 && b->html_tag_seen) {
        h_append(b, n);
    } else if (b->after_body && !b->after_body_done) {
        /* Synthesized-root docs: rides the top chain; the commit
         * split peels it to the html level after the body. */
        h_top_append(b, n);
    } else {
        h_append(b, n);
    }
}

/* WHATWG processing-instruction target: ASCII alpha or '_' first,
 * then ASCII alnum / '_' / '-'; targets starting with "xml"
 * (case-insensitive) stay bogus comments, as do invalid names. */
static int h_pi_valid_target(const char* s, size_t len) {
    if (len == 0) return 0;
    unsigned char c = (unsigned char)s[0];
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_'))
        return 0;
    for (size_t i = 1; i < len; i++) {
        unsigned char d = (unsigned char)s[i];
        if (!((d >= 'A' && d <= 'Z') || (d >= 'a' && d <= 'z') ||
              (d >= '0' && d <= '9') || d == '_' || d == '-'))
            return 0;
    }
    if (len >= 3 && h_lower(s[0]) == 'x' && h_lower(s[1]) == 'm' &&
        h_lower(s[2]) == 'l')
        return 0;
    return 1;
}

/* WHATWG bogus comment (13.2.5.41/13.2.5.7): a comment whose
 * data is the raw bytes to the first '>' (or EOF). */
static void h_bogus_comment(HBuilder* b, const char* data,
                            size_t len) {
    /* 13.2.5.41: NUL in bogus-comment data becomes U+FFFD. */
    char* buf = (char*)leptris_pool_alloc(b->pool, 3 * len + 1);
    if (!buf) return;
    size_t o = 0;
    for (size_t i = 0; i < len; i++) {
        if (data[i] == 0) {
            /* U+FFFD is EF BF BD — this site had BD/BF swapped
             * (plain-text-unsafe:12/13). */
            buf[o++] = (char)0xEF;
            buf[o++] = (char)0xBF;
            buf[o++] = (char)0xBD;
        } else {
            buf[o++] = data[i];
        }
    }
    LeptrisCommentNode* c =
        leptris_comment_create(buf, o, b->pool);
    if (!c) return;
    c->owner_doc = b->doc;
    if (b->whatwg && !b->left_initial) {
        /* Initial mode: a Document-level child (the prolog
         * chain), exactly like a leading <!-- comment. */
        if (b->prolog_tail)
            leptris_node_set_next_sibling(b->prolog_tail,
                                          (LeptrisNodeRef)c);
        else
            b->prolog_head = (LeptrisNodeRef)c;
        b->prolog_tail = (LeptrisNodeRef)c;
        return;
    }
    h_append(b, (LeptrisNodeRef)c);
}

/* Pop the open stack down to (and including) index d. */
static void h_pop_to(HBuilder* b, size_t d) {
    b->depth = d;
}

/* Create + attach a foreign element (SVG/MathML namespace URI,
 * case-adjusted name), foster-aware via h_append. */
static LeptrisElement h_open_foreign(HBuilder* b, const char* name,
                                     int ns) {
    const char* store = name;
    const char* adj = (ns == H_NS_SVG) ? h_svg_name(name) : NULL;
    if (adj) store = adj;
    LeptrisStringView nv = leptris_sv_from_cstr(store);
    LeptrisElement e = leptris_element_create_with_view(nv, b->pool);
    if (!e) return NULL;
    leptris_root_doc_register(e, b->doc);
    b->left_initial = 1;
    leptris_element_set_namespace_uri_view(
        e, leptris_sv_from_cstr(
               ns == H_NS_SVG ? H_SVG_URI : H_MATH_URI));
    h_append(b, (LeptrisNodeRef)e);
    if (b->depth == 0 && !b->root) b->root = e;
    if (b->depth < 256) {
        b->open[b->depth] = e;
        b->open_tail[b->depth] = NULL;
        b->open_ns[b->depth] = (uint8_t)ns;
        b->open_id[b->depth] = h_tag_id(store);
        b->depth++;
    }
    return e;
}

/* #1285 slice 5: zero-re-copy element open. `name` is a NUL-
 * terminated POOL-OWNED lowercased string (h_pooled_lower) or a
 * static literal — both live for the document, so the element
 * borrows it directly: no create_with_view copy, no QName split
 * (HTML keeps qualified names literally, tests14:1/3 — the whole
 * token IS the wanted name), no colon re-copy undoing the split.
 * Ownership matches create_with_view's pool copy exactly (rename
 * replaces, never frees). */
static LeptrisElement h_open_element_borrowed(HBuilder* b, char* name,
                                              uint8_t tid) {
    LeptrisElement e = (LeptrisElement)leptris_pool_alloc(
        b->pool, sizeof(struct leptris_element));
    if (!e) return NULL;
    memset(e, 0, sizeof(struct leptris_element));
    e->base.type = LEPTRIS_NODE_TYPE_ELEMENT;
    elem_set_name(e, name);
    size_t nl = strlen(name);
    e->name_len = (nl > 254) ? 0xFF : (uint8_t)nl;
    e->name_hash = leptris_name_hash_compute(name);
    leptris_root_doc_register(e, b->doc);
    b->left_initial = 1;
    h_append(b, (LeptrisNodeRef)e);
    if (b->depth == 0 && !b->root) b->root = e;
    if (b->depth < 256) {
        b->open[b->depth] = e;
        b->open_tail[b->depth] = NULL;
        b->open_ns[b->depth] = H_NS_HTML;
        b->open_id[b->depth] = tid;
        b->depth++;
    }
    return e;
}

static LeptrisElement h_open_element(HBuilder* b, const char* name) {
    /* Synthesized opens pass string literals (process lifetime) —
     * the borrowed path stores them with zero copies. */
    return h_open_element_borrowed(b, (char*)name, h_tag_id(name));
}

/* Case-insensitive C-string compare (ASCII). */
static int h_ieq_raw(const char* a, const char* bname) {
    if (!a) return 0;
    while (*a && *bname) {
        if (h_lower(*a) != *bname) return 0;
        a++; bname++;
    }
    return *a == 0 && *bname == 0;
}

/* ---- #659 WHATWG adoption agency (13.2.6.4.7) ----
 * The list of active formatting elements + reconstruct + the
 * agency itself. Stack positions are oldest-first in open[]
 * (open[depth-1] is the current node), which is the spec stack
 * inverted; "above X" = open[i-1], "below X" = open[i+1]. */

static int h_stack_find(HBuilder* b, LeptrisElement e) {
    for (size_t i = 0; i < b->depth; i++)
        if (b->open[i] == e) return (int)i;
    return -1;
}

/* Entry index of el anywhere in the list (-1 if absent). */
static int h_afe_index_of(HBuilder* b, LeptrisElement el) {
    for (int i = 0; i < b->afe_n; i++)
        if (!b->afe_marker[i] && b->afe[i] == el) return i;
    return -1;
}

/* Last entry after the last marker whose name is subject. */
static int h_afe_find(HBuilder* b, const char* subject);

static int h_afe_find_kind(HBuilder* b, const char* subject) {
    int last_cell = -1;
    for (int i = 0; i < b->afe_n; i++)
        if (b->afe_marker[i] && !b->afe_mkind[i]) last_cell = i;
    if (last_cell < 0) {
        /* No cell marker: plain marker scoping - a table marker
         * blocks (a(blah) outside the table stays un-closed,
         * tests1:78/91). */
        return h_afe_find(b, subject);
    }
    /* Inside a cell: table markers are transparent to the dup
     * close (the in-cell a3 survives an inner table,
     * tests1:31/102). */
    for (int i = b->afe_n - 1; i > last_cell; i--) {
        if (b->afe_marker[i]) continue;
        const char* n = leptris_element_name(b->afe[i]);
        if (n && strcmp(n, subject) == 0) return i;
    }
    return h_afe_find(b, subject);
}

static int h_afe_find(HBuilder* b, const char* subject) {
    int last_marker = -1;
    for (int i = 0; i < b->afe_n; i++)
        if (b->afe_marker[i]) last_marker = i;
    for (int i = b->afe_n - 1; i > last_marker; i--)
        if (!b->afe_marker[i]) {
            const char* n = leptris_element_name(b->afe[i]);
            if (n && strcmp(n, subject) == 0) return i;
        }
    return -1;
}

/* Any formatting entry regardless of markers (adoption agency
 * searches the whole list; markers only fence the a-dup rule). */
static int h_afe_find_any(HBuilder* b, const char* subject) {
    for (int i = b->afe_n - 1; i >= 0; i--) {
        if (b->afe_marker[i]) continue;
        const char* n = leptris_element_name(b->afe[i]);
        if (n && strcmp(n, subject) == 0) return i;
    }
    return -1;
}

static void h_afe_remove_idx(HBuilder* b, int idx) {
    if (idx < 0 || idx >= b->afe_n) return;
    memmove(&b->afe[idx], &b->afe[idx + 1],
            (b->afe_n - idx - 1) * sizeof(b->afe[0]));
    memmove(&b->afe_mkind[idx], &b->afe_mkind[idx + 1],
            (size_t)(b->afe_n - idx - 1));
    memmove(&b->afe_marker[idx], &b->afe_marker[idx + 1],
            (b->afe_n - idx - 1));
    b->afe_n--;
}

static void h_afe_clear_to_marker(HBuilder* b) {
    while (b->afe_n > 0) {
        int marker = b->afe_marker[b->afe_n - 1];
        b->afe_n--;
        if (marker) break;
    }
}

/* Same token identity (name + attribute multiset) — the Noah's
 * Ark clause compares attributes as parsed. */
static int h_fmt_same(LeptrisElement a, LeptrisElement b2) {
    if (a == b2) return 1;
    const char* na = leptris_element_name(a);
    const char* nb = leptris_element_name(b2);
    if (!na || !nb || strcmp(na, nb) != 0) return 0;
    int ca = 0, cb = 0;
    for (struct leptris_attribute* x =
             leptris_element_get_first_attribute(a);
         x; x = leptris_attr_next(x))
        ca++;
    for (struct leptris_attribute* x =
             leptris_element_get_first_attribute(b2);
         x; x = leptris_attr_next(x))
        cb++;
    if (ca != cb) return 0;
    for (struct leptris_attribute* x =
             leptris_element_get_first_attribute(a);
         x; x = leptris_attr_next(x)) {
        int found = 0;
        for (struct leptris_attribute* y =
                 leptris_element_get_first_attribute(b2);
             y; y = leptris_attr_next(y))
            if (strcmp(attr_cname(x), attr_cname(y)) == 0 &&
                strcmp(attr_cvalue(x), attr_cvalue(y)) == 0) {
                found = 1;
                break;
            }
        if (!found) return 0;
    }
    return 1;
}

/* Push with the Noah's Ark clause: a fourth same-identity entry
 * after the last marker drops the earliest one. */
static void h_afe_push(HBuilder* b, LeptrisElement e) {
    int last_marker = -1;
    for (int i = 0; i < b->afe_n; i++)
        if (b->afe_marker[i]) last_marker = i;
    int same = 0, earliest = -1;
    for (int i = last_marker + 1; i < b->afe_n; i++) {
        if (b->afe_marker[i]) break;
        if (h_fmt_same(e, b->afe[i])) {
            same++;
            if (earliest < 0) earliest = i;
        }
    }
    if (same >= 3 && earliest >= 0) h_afe_remove_idx(b, earliest);
    if (b->afe_n >= 64) return;
    b->afe[b->afe_n] = e;
    b->afe_marker[b->afe_n] = 0;
    b->afe_n++;
}

static void h_afe_marker_push(HBuilder* b) {
    if (b->afe_n >= 64) return;
    b->afe[b->afe_n] = NULL;
    b->afe_marker[b->afe_n] = 1;
    b->afe_mkind[b->afe_n] = 0;   /* cell/scope marker */
    b->afe_n++;
}

static void h_afe_table_marker_push(HBuilder* b) {
    if (b->afe_n >= 64) return;
    b->afe[b->afe_n] = NULL;
    b->afe_marker[b->afe_n] = 1;
    b->afe_mkind[b->afe_n] = 1;   /* table marker */
    b->afe_n++;
}

/* Unattached re-creation of an element for the token it was
 * created from (13.2.6.1): same name + parsed attributes. */
static LeptrisElement h_afe_clone(HBuilder* b, LeptrisElement src) {
    const char* n = leptris_element_name(src);
    if (!n) return NULL;
    LeptrisElement c =
        leptris_element_create_with_view(leptris_sv_from_cstr(n),
                                         b->pool);
    if (!c) return NULL;
    leptris_root_doc_register(c, b->doc);
    for (struct leptris_attribute* a =
             leptris_element_get_first_attribute(src);
         a; a = leptris_attr_next(a))
        leptris_element_add_attribute(
            c, leptris_sv_from_cstr(attr_cname(a)),
            leptris_sv_from_cstr(attr_cvalue(a)), b->pool);
    return c;
}

/* Attach + push one reconstruction clone at the current
 * insertion point (append_child unlinks from any old parent). */
static LeptrisElement h_afe_open_clone(HBuilder* b, LeptrisElement src) {
    const char* n = leptris_element_name(src);
    if (!n) return NULL;
    LeptrisElement c =
        leptris_element_create_with_view(leptris_sv_from_cstr(n),
                                         b->pool);
    if (!c) return NULL;
    leptris_root_doc_register(c, b->doc);
    for (struct leptris_attribute* a =
             leptris_element_get_first_attribute(src);
         a; a = leptris_attr_next(a))
        leptris_element_add_attribute(
            c, leptris_sv_from_cstr(attr_cname(a)),
            leptris_sv_from_cstr(attr_cvalue(a)), b->pool);
    h_append(b, (LeptrisNodeRef)c);
    if (b->depth == 0 && !b->root) b->root = c;
    if (b->depth < 256) {
        b->open[b->depth] = c;
        b->open_tail[b->depth] = NULL;
        b->open_ns[b->depth] = H_NS_HTML;
        b->open_id[b->depth] = h_tag_id(leptris_element_name(c));
        b->depth++;
    }
    return c;
}

/* Reconstruct the active formatting elements (13.2.4.3): every
 * entry after the last in-stack/marker entry re-opens as a fresh
 * clone at the insertion point. Character and ordinary start
 * tags run this before inserting. */
static void h_reconstruct(HBuilder* b) {
    if (!b->whatwg_adopt || b->afe_n == 0) return;
    /* Raw-text containers hold raw data ("text" insertion mode);
     * no reconstruction runs inside them. */
    if (b->depth > 0) {
        const char* tn = leptris_element_name(b->open[b->depth - 1]);
        if (tn &&
            (strcmp(tn, "title") == 0 || strcmp(tn, "textarea") == 0 ||
             strcmp(tn, "script") == 0 || strcmp(tn, "style") == 0 ||
             strcmp(tn, "xmp") == 0 || strcmp(tn, "iframe") == 0 ||
             strcmp(tn, "noembed") == 0 || strcmp(tn, "noscript") == 0))
            return;
    }
    int i = b->afe_n - 1;
    if (b->afe_marker[i] || h_stack_find(b, b->afe[i]) >= 0) return;
    while (i > 0 && !b->afe_marker[i - 1] &&
           h_stack_find(b, b->afe[i - 1]) < 0)
        i--;
    for (int j = i; j < b->afe_n; j++) {
        LeptrisElement c = h_afe_open_clone(b, b->afe[j]);
        if (c) b->afe[j] = c;
    }
}

/* The adoption agency proper. Returns 1 when the end tag is fully
 * consumed; 0 means no formatting entry matched and the caller
 * runs its generic (any-other-end-tag) handling. */
static int h_afe_end(HBuilder* b, const char* subject, size_t off) {
    if (b->depth > 0) {
        LeptrisElement cur = b->open[b->depth - 1];
        const char* cn = leptris_element_name(cur);
        if (cn && strcmp(cn, subject) == 0 &&
            h_afe_index_of(b, cur) < 0) {
            b->depth--;
            return 1;
        }
    }
    for (int outer = 0; outer < 8; outer++) {
        int fi = h_afe_find_any(b, subject);
        if (fi < 0) return 0;
        LeptrisElement fe = b->afe[fi];
        int si = h_stack_find(b, fe);
        if (si < 0) {
            h_afe_remove_idx(b, fi);
            return 1;
        }
        /* AAA scope step: the formatting element must be IN SCOPE.
         * A scope terminator between the current node and it
         * (a table cell boundary etc.) ignores the token and KEEPS
         * the entry (tests1:21/94: </b> inside a cell with <b>
         * opened above the table). */
        {
            int in_scope = 1;
            for (size_t k = b->depth; k > (size_t)si + 1; k--) {
                uint8_t kid = b->open_id[k - 1];
                if (b->open_ns[k - 1] != H_NS_HTML ||
                    kid == h_id_applet ||
                    kid == h_id_caption ||
                    kid == h_id_table ||
                    kid == h_id_td ||
                    kid == h_id_th ||
                    kid == h_id_marquee ||
                    kid == h_id_object ||
                    kid == h_id_template ||
                    h_is_int_point(b, (int)(k - 1))) {
                    in_scope = 0;
                    break;
                }
            }
            if (!in_scope) {
                /* The scope-ignored end still removes the entry
                 * - reconstruct must not resurrect it (tests1:21:
                 * </b> behind the table; the b stays open on the
                 * stack but never re-wraps). */
                h_afe_remove_idx(b, fi);
                return 1;
            }
        }
        /* html5lib adoption-agency-1.3: the formatting element is
         * in the stack and in scope, but open elements sit above
         * it (it is not the current node). Parsing proceeds. */
        if (b->whatwg_adopt && b->depth != (size_t)si + 1) {
            h_diag(b, "adoption-agency-1.3", off,
                   "</%s> formatting element is not the current node",
                   subject);
        }
        int fbi = -1;
        for (size_t k = (size_t)si + 1; k < b->depth; k++) {
            /* Only HTML-namespace elements are furthest-block
             * candidates — foreign elements with special-looking
             * names (svg tr) are ordinary foreign content. The
             * NAME is fetched (not open_id): this walk runs
             * mid-AFE, between stack splices, where the id stack
             * is not yet the source of truth (webkit02:14). */
            if (b->open_ns[k] == H_NS_HTML &&
                h_is_special_ww(leptris_element_name(b->open[k]))) {
                fbi = (int)k;
                break;
            }
        }
        if (fbi < 0) {
            b->depth = (size_t)si;
            h_afe_remove_idx(b, fi);
            return 1;
        }
        LeptrisElement fb = b->open[fbi];
        LeptrisElement ancestor =
            si > 0 ? b->open[si - 1] : NULL;   /* NULL = top chain */
        int bookmark = fi;
        /* Pre-removal stack snapshot: the inner loop walks the
         * neighbors nodes had before this algorithm removed any
         * of them. */
        LeptrisElement snap[256];
        size_t snapn = b->depth;
        memcpy(snap, b->open, snapn * sizeof(snap[0]));
        LeptrisElement node = fb, last = fb;
        int inner = 0;
        for (;;) {
            inner++;
            int ni = -1;
            for (size_t k = 0; k < snapn; k++)
                if (snap[k] == node) {
                    ni = (int)k;
                    break;
                }
            if (ni <= 0) break;
            LeptrisElement above = snap[ni - 1];
            if (above == fe) break;
            int ai = h_afe_index_of(b, above);
            if (inner > 3 && ai >= 0) {
                h_afe_remove_idx(b, ai);
                if (bookmark > ai) bookmark--;
                ai = -1;
            }
            if (ai < 0) {
                /* Not a formatting entry: drop it from the real
                 * stack; the snapshot keeps its old position for
                 * navigation. */
                int ri = h_stack_find(b, above);
                if (ri >= 0) {
                    memmove(&b->open[ri], &b->open[ri + 1],
                            (b->depth - ri - 1) *
                                sizeof(b->open[0]));
                    memmove(&b->open_ns[ri], &b->open_ns[ri + 1],
                            (b->depth - ri - 1));
                    b->depth--;
                }
                node = above;
                continue;
            }
            LeptrisElement cl = h_afe_clone(b, above);
            if (!cl) break;
            b->afe[ai] = cl;
            int ri = h_stack_find(b, above);
            if (ri >= 0) b->open[ri] = cl;
            snap[ni - 1] = cl;
            if (last == fb) bookmark = ai + 1;
            leptris_element_append_child_internal_doc(
                cl, (LeptrisNodeRef)last, b->doc);
            last = node = cl;
        }
        {
            /* Steps 14-16 run even when the inner loop broke at
             * once (lastNode == furthestBlock): moving the block
             * out of the formatting element IS the adoption. The
             * appropriate place is a plain append, or foster
             * parenting when the ancestor is a table context.
             * Either way the block is ADOPTED: unlink it from the
             * formatting element's chain FIRST - the foster
             * splice links siblings manually, a stale link would
             * show the block (and everything after it) under BOTH
             * parents (tests19:95). */
            leptris_node_unlink((LeptrisNodeRef)last);
            if (ancestor &&
                h_is_table_context(ancestor)) {
                int ti = (int)b->depth - 1;
                while (ti >= 0 && !h_ieq_raw(
                            leptris_element_name(b->open[ti]),
                            "table"))
                    ti--;
                if (ti >= 1) {
                    h_insert_before(b, b->open[ti - 1],
                                    b->open[ti], (LeptrisNodeRef)last);
                } else {
                    /* Top-chain splice before the table node. */
                    if (b->top_head) {
                        if (b->top_head ==
                            (LeptrisNodeRef)b->open[0]) {
                            leptris_node_set_next_sibling(
                                (LeptrisNodeRef)last, b->top_head);
                            b->top_head = (LeptrisNodeRef)last;
                        } else {
                            LeptrisNodeRef prev = b->top_head;
                            while (prev) {
                                LeptrisNodeRef nx =
                                    leptris_node_get_next_sibling(
                                        prev);
                                if (nx == (LeptrisNodeRef)b->open[0])
                                    break;
                                prev = nx;
                            }
                            if (prev) {
                                leptris_node_set_next_sibling(
                                    prev, (LeptrisNodeRef)last);
                                leptris_node_set_next_sibling(
                                    (LeptrisNodeRef)last,
                                    (LeptrisNodeRef)b->open[0]);
                            }
                        }
                    }
                }
            } else if (ancestor) {
                leptris_element_append_child_internal_doc(
                    ancestor, (LeptrisNodeRef)last, b->doc);
            } else {
                h_top_append(b, (LeptrisNodeRef)last);
            }
        }
        /* New formatting element inside the furthest block: it
         * adopts the block's children, then is appended. */
        LeptrisElement ne = h_afe_clone(b, fe);
        if (!ne) return 1;
        LeptrisNodeRef c = leptris_node_first_child_internal(
            (LeptrisNode*)fb);
        while (c) {
            LeptrisNodeRef nx = leptris_node_get_next_sibling(c);
            leptris_element_append_child_internal_doc(
                ne, c, b->doc);
            c = nx;
        }
        leptris_element_append_child_internal_doc(
            fb, (LeptrisNodeRef)ne, b->doc);
        h_afe_remove_idx(b, fi);
        if (bookmark > fi) bookmark--;
        if (bookmark > b->afe_n) bookmark = b->afe_n;
        if (b->afe_n < 64) {
            memmove(&b->afe[bookmark + 1], &b->afe[bookmark],
                    (b->afe_n - bookmark) * sizeof(b->afe[0]));
            memmove(&b->afe_marker[bookmark + 1],
                    &b->afe_marker[bookmark],
                    (b->afe_n - bookmark));
            b->afe[bookmark] = ne;
            b->afe_marker[bookmark] = 0;
            b->afe_n++;
        }
        int ri = h_stack_find(b, fe);
        /* The open stack's PARALLEL arrays must move together: a
         * memmove that skips open_id desyncs the implied-end /
         * fence walks (which read ids directly). ne is a clone
         * of fe: same name, same id. */
        uint8_t fe_id = H_ID_UNKNOWN;
        if (ri >= 0) {
            fe_id = b->open_id[ri];
            memmove(&b->open[ri], &b->open[ri + 1],
                    (b->depth - ri - 1) * sizeof(b->open[0]));
            memmove(&b->open_ns[ri], &b->open_ns[ri + 1],
                    (b->depth - ri - 1));
            memmove(&b->open_id[ri], &b->open_id[ri + 1],
                    (b->depth - ri - 1));
            b->depth--;
        }
        /* Insert the new element immediately below (more recent
         * than) the furthest block's stack position. */
        int fbpos = h_stack_find(b, fb);
        if (fbpos >= 0 && b->depth < 256) {
            memmove(&b->open[fbpos + 2], &b->open[fbpos + 1],
                    (b->depth - fbpos - 1) * sizeof(b->open[0]));
            memmove(&b->open_ns[fbpos + 2],
                    &b->open_ns[fbpos + 1],
                    (b->depth - fbpos - 1));
            memmove(&b->open_id[fbpos + 2],
                    &b->open_id[fbpos + 1],
                    (b->depth - fbpos - 1));
            b->open[fbpos + 1] = ne;
            b->open_ns[fbpos + 1] = H_NS_HTML;
            b->open_id[fbpos + 1] = fe_id;
            b->depth++;
        }
    }
    return 1;
}

/* Create + attach an element; push==0 leaves the stack alone
 * (synthesis helpers run at commit time). */
static LeptrisElement h_open_named(HBuilder* b, const char* name,
                                   int push) {
    LeptrisStringView nv = leptris_sv_from_cstr(name);
    LeptrisElement e = leptris_element_create_with_view(nv, b->pool);
    if (!e) return NULL;
    leptris_root_doc_register(e, b->doc);
    h_append(b, (LeptrisNodeRef)e);
    if (b->depth == 0 && !b->root) b->root = e;
    if (push && b->depth < 256) {
        b->open[b->depth] = e;
        b->open_tail[b->depth] = NULL;
        b->open_ns[b->depth] = H_NS_HTML;
        b->open_id[b->depth] = h_tag_id(name);
        b->depth++;
    }
    return e;
}

/* Create + attach an element directly under an explicit parent
 * (synthesis: head/body under html, off the open-element stack). */
static LeptrisElement h_new_child(HBuilder* b, LeptrisElement parent,
                                  const char* name) {
    LeptrisStringView nv = leptris_sv_from_cstr(name);
    LeptrisElement e = leptris_element_create_with_view(nv, b->pool);
    if (!e) return NULL;
    leptris_root_doc_register(e, b->doc);
    hb_put(b, parent, (LeptrisNodeRef)e);
    return e;
}


/* #659 head/body split over `html`'s current child chain: lift
 * the leading head run (bounded by the structural-body marker)
 * into a <head> spliced in as first child; move the rest into a
 * <body> appended last — unless an explicit <body> element is
 * already among the rest (explicit html), where the rest stays.
 * The chain stays attached throughout (no detach/reattach). */
static LeptrisElement h_create_unattached(HBuilder* b, const char* name) {
    LeptrisStringView nv = leptris_sv_from_cstr(name);
    LeptrisElement e = leptris_element_create_with_view(nv, b->pool);
    if (e) leptris_root_doc_register(e, b->doc);
    return e;
}

static void h_split_head_body(HBuilder* b, LeptrisElement html,
                              LeptrisNodeRef orig_head) {
    LeptrisNodeRef head_end = orig_head;   /* first non-head node */
    /* #659 "before head" (tests19): comments/PIs tokenized before
     * the head phase begins (structural <head> tag or first
     * head-eligible element) are children of the HTML element,
     * ahead of the spliced <head> — an html prefix. Once head
     * content has begun, comments join the head run. */
    LeptrisNodeRef head_start = NULL;      /* first head-run node */
    /* After-</head> whitespace (webkit01:35/36): skipped by the
     * run walk and re-wired as html children between head and the
     * rest (13.2.6.4.6 after-head inserts at the html level). */
    LeptrisNodeRef ws_first = NULL, ws_last = NULL;
    /* After-</head> comments are DEFERRED (cut from the chain,
     * re-linked as html children between head and body) while the
     * walk keeps going - head-eligible elements after them still
     * process INTO the head (13.2.6.4.6, tests3:3). */
    LeptrisNodeRef cm_first = NULL, cm_last = NULL;
    LeptrisNodeRef walk_prev = NULL;
    int run_after_explicit = 0;
    LeptrisNodeRef prefix_last = NULL;
    size_t prefix_count = 0;
    /* #659 an explicit <head> child of html IS the head element —
     * adopt it, never wrap it in a synthesized one (tests1:7/8). */
    LeptrisNodeRef explicit_head = NULL;
    int past_head_tag =
        (b->head_tag_seen && !b->head_tag_tail);
    int past_head_end =
        (b->head_end_seen && !b->head_end_tail);
    if (!(b->lift_closed && !b->lift_boundary)) {
        while (head_end) {
            /* Past </html>: any comment/PI is a DOCUMENT epilog
             * node - cut it from the chain wherever it appears
             * (tests18:34). */
            {
                int hty0 = leptris_node_get_type(head_end);
                if (b->whatwg && b->after_html &&
                    (hty0 == LEPTRIS_NODE_TYPE_COMMENT ||
                     hty0 == LEPTRIS_NODE_TYPE_PI)) {
                    LeptrisNodeRef cn = leptris_node_get_next_sibling(
                        head_end);
                    if (walk_prev)
                        leptris_node_set_next_sibling(walk_prev, cn);
                    else
                        orig_head = cn;
                    if (!b->epilog_first)
                        b->epilog_first = head_end;
                    else
                        leptris_node_set_next_sibling(b->epilog_last,
                                                      head_end);
                    b->epilog_last = head_end;
                    head_end = cn;
                    continue;
                }
            }
            /* WHATWG "in head": comments (and PI-ish bogus
             * comments) are head children — neutral in the run,
             * never ending it. html4 keeps libxml2's shape (they
             * ride in body). */
            int hty = leptris_node_get_type(head_end);
            if (hty == LEPTRIS_NODE_TYPE_COMMENT ||
                hty == LEPTRIS_NODE_TYPE_PI) {
                /* leptris#389: once a structural <body> token has
                 * opened the in-body window, a comment is BODY
                 * content (13.2.6.4.4 inserts at the current node)
                 * — end the head run here so the comment leads the
                 * rest into the body, instead of joining the head
                 * run or the after-head deferral. */
                if (b->body_tag_seen)
                    break;
                if (b->whatwg_head_set) {
                    if (past_head_end) {
                        /* After </head>: the comment is an html
                         * child between head and body - DEFER it,
                         * CUT it out of the chain, keep walking.
                         * The new segment tail is NULLED so the
                         * suffix append cannot cycle back into
                         * the chain. */
                        LeptrisNodeRef cn =
                            leptris_node_get_next_sibling(head_end);
                        if (walk_prev)
                            leptris_node_set_next_sibling(walk_prev,
                                                          cn);
                        else
                            orig_head = cn;
                        if (b->after_html) {
                            /* Past </html>: a DOCUMENT epilog
                             * node, outside html entirely
                             * (tests18:34). */
                            if (!b->epilog_first)
                                b->epilog_first = head_end;
                            else
                                leptris_node_set_next_sibling(
                                    b->epilog_last, head_end);
                            b->epilog_last = head_end;
                        } else {
                            if (!cm_first)
                                cm_first = head_end;
                            else
                                leptris_node_set_next_sibling(
                                    cm_last, head_end);
                            leptris_node_set_next_sibling(head_end,
                                                          NULL);
                            cm_last = head_end;
                        }
                        head_end = cn;
                        continue;
                    }
                    if (!head_start && !past_head_tag) {
                        /* Before head: html prefix (13.2.6.3.2 —
                         * the current node is the html element). */
                        prefix_last = head_end;
                        prefix_count++;
                        if (head_end == b->head_tag_tail)
                            past_head_tag = 1;
                        if (head_end == b->head_end_tail)
                            past_head_end = 1;
                        walk_prev = head_end;
head_end =
                            leptris_node_get_next_sibling(head_end);
                        continue;
                    }
                    if (!head_start) head_start = head_end;
                    if (head_end == b->head_end_tail)
                        past_head_end = 1;
                    walk_prev = head_end;
head_end = leptris_node_get_next_sibling(head_end);
                    continue;
                }
                break;
            }
            if (hty == LEPTRIS_NODE_TYPE_TEXT) {
                /* #729: a whitespace text before the head run has
                 * started. "before head" (13.2.6.4.1) ignores a
                 * whitespace character token — cut it and keep
                 * walking so an explicit <head> below still opens
                 * the head phase. "in head" (13.2.6.4.4) inserts
                 * whitespace into the head — a leading ws text
                 * after the <head> tag starts the head run (the
                 * common pretty-printed "<head>\n  <meta>"
                 * shape). Non-whitespace text still switches to
                 * the body and ends the run. */
                if (b->whatwg_head_set && !head_start && !past_head_end &&
                    !b->frameset &&
                    (b->head_tag_seen || b->head_end_seen ||
                     (!b->body_tag_seen && !b->body_seen && !b->after_body &&
                      !b->after_html))) {
                    const char* tx = leptris_text_node_get_content(head_end);
                    int ws = 1;
                    if (tx)
                        for (const char* w = tx; *w; w++)
                            if (!h_is_ws(*w)) { ws = 0; break; }
                    if (ws) {
                        if (!past_head_tag) {
                            LeptrisNodeRef nn =
                                leptris_node_get_next_sibling(head_end);
                            if (walk_prev)
                                leptris_node_set_next_sibling(walk_prev, nn);
                            else
                                orig_head = nn;
                            if (head_end == b->head_tag_tail)
                                past_head_tag = 1;
                            head_end = nn;
                            continue;
                        }
                        head_start = head_end;
                        if (head_end == b->head_end_tail)
                            past_head_end = 1;
                        walk_prev = head_end;
head_end =
                            leptris_node_get_next_sibling(head_end);
                        continue;
                    }
                }
                /* "in head" whitespace stays head content (13.2.6.4.4
                 * inserts whitespace into the current node; tests1:51);
                 * non-whitespace text switches to body. AFTER </head>
                 * the phase is "after head": even whitespace is an
                 * html child between head and body
                 * (webkit01:35). */
                if (b->whatwg_head_set && head_start && !past_head_end) {
                    const char* tx =
                        leptris_text_node_get_content(head_end);
                    int ws = 1;
                    if (tx)
                        for (const char* w = tx; *w; w++)
                            if (!h_is_ws(*w)) { ws = 0; break; }
                    if (ws) {
                        if (head_end == b->head_end_tail)
                            past_head_end = 1;
                        walk_prev = head_end;
head_end =
                            leptris_node_get_next_sibling(head_end);
                        continue;
                    }
                    /* Character-token granularity: the whitespace
                     * PREFIX of a mixed run is head content; the
                     * first non-ws char switches to body - split
                     * the node (tests5:2/7/8: <style>...</style> --
                     * > keeps the space in head, "--> x" in
                     * body). */
                    if (tx) {
                        const char* w2 = tx;
                        while (*w2 && h_is_ws(*w2)) w2++;
                        if (w2 > tx && *w2) {
                            LeptrisTextNode* tail =
                                leptris_text_create(
                                    w2, strlen(w2), b->pool, b->doc);
                            if (tail) {
                                leptris_node_set_next_sibling(
                                    (LeptrisNodeRef)tail,
                                    leptris_node_get_next_sibling(
                                        head_end));
                                leptris_node_set_next_sibling(
                                    head_end, (LeptrisNodeRef)tail);
                                ((char*)tx)[w2 - tx] = '\0';
                                /* content_len is authoritative -
                                 * the node now ends at the NUL. */
                                ((LeptrisTextNode*)head_end)
                                    ->content_len =
                                    (size_t)(w2 - tx);
                                head_end = leptris_node_get_next_sibling(
                                    head_end);
                                continue;
                            }
                        }
                    }
                }
                if (b->whatwg_head_set && past_head_end &&
                    !b->after_html) {
                    const char* tx =
                        leptris_text_node_get_content(head_end);
                    int ws = 1;
                    if (tx)
                        for (const char* w = tx; *w; w++)
                            if (!h_is_ws(*w)) { ws = 0; break; }
                    if (ws) {
                        if (!ws_first) ws_first = head_end;
                        ws_last = head_end;
                        walk_prev = head_end;
head_end =
                            leptris_node_get_next_sibling(head_end);
                        continue;
                    }
                }
                break;
            }
            if (hty != LEPTRIS_NODE_TYPE_ELEMENT)
                break;
            /* After </html>: later content is body content, even
             * head-eligible elements (tests1:93). After </head>
             * alone, head elements still process INTO the head
             * (13.2.6.4.3; template.dat:104, tests3:1/2). */
            if (past_head_end && b->after_html) break;
            const char* hn = leptris_element_name((LeptrisElement)head_end);
            /* An explicit <head> child IS the head element — adopt
             * it; the head run ends at it (tests1:7/8). */
            if (h_ieq_raw(hn, "head")) {
                explicit_head = head_end;
                walk_prev = head_end;
                walk_prev = head_end;
head_end = leptris_node_get_next_sibling(head_end);
                /* With a </head> close the walk CONTINUES: later
                 * style/script/title/... still process INTO the
                 * adopted head (13.2.6.4.3 after-head in-head
                 * rules; tests3:3). Without one, the run ends at
                 * the explicit head as before (tests1:7/8). */
                if (b->head_end_seen) {
                    past_head_end = 1;
                    run_after_explicit = 1;
                    continue;
                }
                break;
            }
            /* #659 two modes: WHATWG lifts the full "in head" set;
             * the html4-compat entry lifts only title/meta/link/
             * base (libxml2 leaves leading script/style in body). */
            int head_el =
                h_ieq_raw(hn, "title") || h_ieq_raw(hn, "meta") ||
                h_ieq_raw(hn, "link") || h_ieq_raw(hn, "base");
            if (b->whatwg_head_set)
                head_el = head_el || h_ieq_raw(hn, "basefont") ||
                          h_ieq_raw(hn, "bgsound") ||
                          h_ieq_raw(hn, "script") ||
                          h_ieq_raw(hn, "style") ||
                          h_ieq_raw(hn, "noframes") ||
                          h_ieq_raw(hn, "noscript") ||
                          h_ieq_raw(hn, "template");
            if (!head_el)
                break;
            if (!head_start) head_start = head_end;
            if (head_end == b->head_end_tail)
                past_head_end = 1;
            walk_prev = head_end;
head_end = leptris_node_get_next_sibling(head_end);
            /* A structural <body> ends the head phase. */
            if (b->lift_boundary && head_end == b->lift_boundary) {
                walk_prev = head_end;
head_end = leptris_node_get_next_sibling(head_end);
                break;
            }
        }
    }
    /* A non-empty run hands the tail to the body (possibly NULL
     * when the run consumed everything); an empty run keeps the
     * whole chain as the rest. */
    LeptrisNodeRef rest = (head_end == orig_head) ? orig_head : head_end;

    /* An explicit <body> among the rest keeps the rest in place. */
    for (LeptrisNodeRef c = rest; c;
         c = leptris_node_get_next_sibling(c)) {
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT &&
            h_ieq_raw(leptris_element_name((LeptrisElement)c), "body"))
            return;
    }

    /* <head> spliced in as the first child (after any html prefix),
     * owning the head run. An explicit <head> child is ADOPTED as
     * the head element itself (tests1:7/8). */
    LeptrisElement html_first_new = NULL;
    int head_spliced = 0;
    if (head_start || explicit_head) {
        int adopt = explicit_head != NULL;
        LeptrisElement head =
            adopt ? (LeptrisElement)explicit_head
                  : h_create_unattached(b, "head");
        if (head) {
            head_spliced = 1;
            html_first_new = head;
            size_t hn = 0;
            LeptrisNodeRef hlast = NULL;
            LeptrisNodeRef run_prev = NULL;
            for (LeptrisNodeRef c = head_start;
                 c && c != (adopt && !run_after_explicit
                                ? explicit_head
                                : head_end); ) {
                LeptrisNodeRef next = leptris_node_get_next_sibling(c);
                if (adopt && c == (LeptrisNodeRef)explicit_head) {
                    /* The adopted head cannot move under itself.
                     * With run_after_explicit the walk continues
                     * PAST it — cut it out of the run chain (the
                     * bridge keeps head_start..hlast contiguous)
                     * or the re-parent writes head as its own
                     * child and every walker circles forever (the
                     * fuzz-nightly timeout of 2026-11-19..22:
                     * head's chain looped head->head->body on a
                     * 41-byte input). */
                    if (run_prev)
                        leptris_node_set_next_sibling(run_prev, next);
                    else
                        head_start = next;
                    c = next;
                    continue;
                }
                /* The run can carry comments (WHATWG in-head) —
                 * set_parent must go through the node-kind setter,
                 * an element-shaped write corrupts them. */
                switch (leptris_node_get_type(c)) {
                    case LEPTRIS_NODE_TYPE_COMMENT:
                        leptris_comment_set_parent((LeptrisCommentNode*)c,
                                                   head);
                        break;
                    case LEPTRIS_NODE_TYPE_TEXT:
                        leptris_textnode_set_parent((LeptrisTextNode*)c,
                                                    head);
                        break;
                    case LEPTRIS_NODE_TYPE_CDATA:
                        leptris_cdata_set_parent((LeptrisCDATANode*)c, head);
                        break;
                    case LEPTRIS_NODE_TYPE_PI:
                        leptris_pi_set_parent((LeptrisPINode*)c, head);
                        break;
                    default:
                        leptris_element_set_parent((LeptrisElement)c, head);
                        break;
                }
                hlast = c;
                run_prev = c;
                hn++;
                c = next;
            }
            if (!adopt) {
                leptris_elem_set_first_child(head, head_start);
                leptris_elem_set_last_child(head, hlast);
                elem_child_count_set(head, (uint32_t)hn);
            } else if (hlast) {
                /* Adopted head keeps its own children; the run
                 * appends after them. */
                LeptrisNodeRef lc =
                    leptris_node_first_child((LeptrisNodeRef)head);
                while (lc &&
                       leptris_node_get_next_sibling(lc))
                    lc = leptris_node_get_next_sibling(lc);
                if (lc) {
                    leptris_node_set_next_sibling(lc, head_start);
                } else {
                    leptris_elem_set_first_child(head, head_start);
                }
                leptris_elem_set_last_child(head, hlast);
                elem_child_count_add(head, (uint32_t)hn);
            }
            if (hlast) leptris_node_set_next_sibling(hlast, NULL);
            leptris_node_set_next_sibling((LeptrisNodeRef)head, rest);
            if (prefix_last) {
                leptris_node_set_next_sibling(prefix_last,
                                              (LeptrisNodeRef)head);
            } else {
                leptris_elem_set_first_child(html,
                                             (LeptrisNodeRef)head);
            }
            leptris_element_set_parent(head, html);
        }
    }


    /* #659 after-head / after-body comments (tests19:3/21): a
     * comment tokenized after the head element closed stays a
     * child of the html element BETWEEN head and body; after a
     * </body>, comments/PIs diverted to the top chain stay html
     * children AFTER the body (text/elements reprocessed into the
     * body). Peel them off the rest first. */
    LeptrisNodeRef suffix_first = NULL, suffix_last = NULL;
    LeptrisNodeRef after_tail = NULL;
    /* The skipped after-head whitespace becomes the LEADING suffix
     * segment - html children between head and body; the suffix
     * machinery below links and counts them (webkit01:35/36). */
    if (ws_first) {
        for (LeptrisNodeRef w2 = ws_first; ; ) {
            leptris_textnode_set_parent((LeptrisTextNode*)w2, html);
            if (w2 == ws_last) break;
            w2 = leptris_node_get_next_sibling(w2);
        }
        if (suffix_first)
            leptris_node_set_next_sibling(ws_last, suffix_first);
        else
            suffix_last = ws_last;
        suffix_first = ws_first;
        if (cm_first && suffix_last != cm_first) {
            leptris_node_set_next_sibling(suffix_last, cm_first);
            suffix_last = cm_last;
        }
    } else if (cm_first) {
        for (LeptrisNodeRef s2 = cm_first; ; ) {
            if (leptris_node_get_type(s2) == LEPTRIS_NODE_TYPE_COMMENT)
                leptris_comment_set_parent(
                    (LeptrisCommentNode*)s2, html);
            else
                leptris_pi_set_parent((LeptrisPINode*)s2, html);
            if (s2 == cm_last) break;
            s2 = leptris_node_get_next_sibling(s2);
        }
        if (suffix_first) {
            if (suffix_last != cm_first) {
                leptris_node_set_next_sibling(suffix_last, cm_first);
                suffix_last = cm_last;
            }
        } else {
            suffix_first = cm_first;
            suffix_last = cm_last;
        }
    }
    if (b->whatwg_head_set && !b->frameset &&
        (rest || b->head_end_seen)) {
        if (b->head_end_seen) {
            /* A structural <body> start tag opens the in-body window:
             * comments after it insert inside the body. Comments/PIs
             * tokenized after </head> but BEFORE the <body> tag are
             * after-head misc nodes and belong on the html level
             * (processing-instructions.dat#117). lift_boundary marks
             * the last node before the <body> token. */
            LeptrisNodeRef peel_limit = NULL;
            if (b->body_tag_seen && b->lift_boundary) {
                for (LeptrisNodeRef t0 = rest; t0;
                     t0 = leptris_node_get_next_sibling(t0)) {
                    int ty0 = leptris_node_get_type(t0);
                    if (ty0 != LEPTRIS_NODE_TYPE_COMMENT &&
                        ty0 != LEPTRIS_NODE_TYPE_PI)
                        break;
                    if (t0 == b->lift_boundary) {
                        peel_limit = t0;
                        break;
                    }
                }
            }
            int in_body_window = b->body_tag_seen && !peel_limit;
            if (!in_body_window) {
            /* Front peel: leading comments/PIs of the rest. Uses
             * its OWN last-marker so the ws-registered suffix
             * segment is MERGED (ws first, then comments), never
             * clobbered (webkit01:35/36). */
            LeptrisNodeRef c = rest;
            LeptrisNodeRef peel_last = NULL;
            while (c &&
                   (leptris_node_get_type(c) ==
                        LEPTRIS_NODE_TYPE_COMMENT ||
                    leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_PI)) {
                peel_last = c;
                if (peel_limit && c == peel_limit) break;
                c = leptris_node_get_next_sibling(c);
            }
            if (peel_last) {
                LeptrisNodeRef peel_first = rest;
                rest = leptris_node_get_next_sibling(peel_last);
                for (LeptrisNodeRef s2 = peel_first; s2 && s2 != rest; ) {
                    LeptrisNodeRef sn = leptris_node_get_next_sibling(s2);
                    if (leptris_node_get_type(s2) ==
                        LEPTRIS_NODE_TYPE_COMMENT)
                        leptris_comment_set_parent(
                            (LeptrisCommentNode*)s2, html);
                    else
                        leptris_pi_set_parent((LeptrisPINode*)s2, html);
                    s2 = sn;
                }
                if (suffix_last)
                    leptris_node_set_next_sibling(suffix_last,
                                                  peel_first);
                else
                    suffix_first = peel_first;
                suffix_last = peel_last;
            }
            }
            /* A comment tokenized BEFORE </html> but after
             * </body> rides in the rest - peel the trailing run
             * to the html level, exactly like the </body>-only
             * path below (webkit01:27: body keeps the ws, the
             * comment follows the body). */
            if (b->after_body && !b->after_body_done) {
                LeptrisNodeRef prev2 = NULL;
                LeptrisNodeRef c2 = rest;
                while (c2) {
                    if (leptris_node_get_type(c2) !=
                            LEPTRIS_NODE_TYPE_COMMENT &&
                        leptris_node_get_type(c2) !=
                            LEPTRIS_NODE_TYPE_PI)
                        prev2 = c2;
                    c2 = leptris_node_get_next_sibling(c2);
                }
                LeptrisNodeRef cand2 =
                    prev2 ? leptris_node_get_next_sibling(prev2)
                          : rest;
                int body_mark2 = 0;
                for (LeptrisNodeRef t3 = cand2; t3;
                     t3 = leptris_node_get_next_sibling(t3))
                    if (t3 == b->ab_body_last) {
                        /* The run reaches in-body content - it
                         * all stays with the body; decide BEFORE
                         * cutting or the run is orphaned
                         * (webkit01:25/26). */
                        body_mark2 = 1;
                        break;
                    }
                if (!body_mark2) {
                    if (prev2) {
                        after_tail = cand2;
                        if (after_tail)
                            leptris_node_set_next_sibling(prev2,
                                                          NULL);
                    } else {
                        after_tail = rest;
                        rest = NULL;
                    }
                }
            }
            /* The head element closed with a tag pair — commit it
             * even when its run was empty, AHEAD of the after-head
             * comments (tests19:3: html > [head, comment, body]). */
            if (!head_spliced) {
                LeptrisElement head = h_create_unattached(b, "head");
                if (head) {
                    head_spliced = 1;
                    html_first_new = head;
                    if (prefix_last)
                        leptris_node_set_next_sibling(
                            prefix_last, (LeptrisNodeRef)head);
                    else
                        leptris_elem_set_first_child(
                            html, (LeptrisNodeRef)head);
                    leptris_element_set_parent(head, html);
                }
            }
        } else if (b->after_body && !b->after_body_done) {
            /* Tail peel: trailing comments/PIs of the rest (the
             * diverted after-body ones) stay html children after
             * the body. */
            LeptrisNodeRef prev = NULL;
            LeptrisNodeRef c = rest;
            while (c) {
                if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_COMMENT &&
                    leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_PI)
                    prev = c;
                c = leptris_node_get_next_sibling(c);
            }
            LeptrisNodeRef cand =
                prev ? leptris_node_get_next_sibling(prev) : rest;
            int body_mark = 0;
            for (LeptrisNodeRef t3 = cand; t3;
                 t3 = leptris_node_get_next_sibling(t3))
                if (t3 == b->ab_body_last) {
                    body_mark = 1;
                    break;
                }
            if (!body_mark) {
                if (prev) {
                    after_tail = cand;
                    if (after_tail)
                        leptris_node_set_next_sibling(prev, NULL);
                } else {
                    after_tail = rest;
                    rest = NULL;
                }
            }
        }
    }

    /* Past-</html> epilog nodes leave html entirely: they are
     * re-linked as the html root's following siblings (document
     * children) after the body assembly below (tests18:34). */
    if (b->epilog_first) {
        LeptrisNodeRef c9 = b->epilog_first;
        for (;;) {
            if (leptris_node_get_type(c9) == LEPTRIS_NODE_TYPE_COMMENT)
                leptris_comment_set_parent(
                    (LeptrisCommentNode*)c9, NULL);
            else
                leptris_pi_set_parent((LeptrisPINode*)c9, NULL);
            if (c9 == b->epilog_last) break;
            c9 = leptris_node_get_next_sibling(c9);
        }
    }
    /* <body> (or <frameset>, #659) owns the rest, then links in
     * as html's last child. When the rest already IS a parsed
     * frameset (the replace-body path), it stays as its own
     * wrapper — no synthesized shell around it. */
    LeptrisElement body = NULL;
    if (b->frameset && rest) {
        /* 13.2.6.4.9 frameset conversion: the body element — with
         * everything accumulated in it — is REMOVED. Everything in
         * the rest run BEFORE the frameset element was body
         * content and drops with it (plain-text-unsafe:19-23);
         * the first frameset element is what replaces the body. */
        LeptrisNodeRef c0 = rest;
        LeptrisNodeRef prev0 = NULL;
        while (c0) {
            if (leptris_node_get_type(c0) == LEPTRIS_NODE_TYPE_ELEMENT &&
                h_ieq_raw(leptris_element_name((LeptrisElement)c0),
                          "frameset"))
                break;
            prev0 = c0;
            c0 = leptris_node_get_next_sibling(c0);
        }
        if (c0) {
            if (prev0)
                leptris_node_set_next_sibling(prev0, NULL);
            body = (LeptrisElement)c0;
        }
    }
    if (body) {
        /* Already owns its children and its place in html's
         * chain — relink defensively and recount. */
        leptris_element_set_parent(body, html);
        if (head_spliced)
            leptris_node_set_next_sibling(
                (LeptrisNodeRef)html_first_new, (LeptrisNodeRef)body);
        else if (!prefix_last)
            leptris_elem_set_first_child(html, (LeptrisNodeRef)body);
        size_t cnt = 0;
        for (LeptrisNodeRef c =
                 leptris_node_first_child((LeptrisNodeRef)html);
             c; c = leptris_node_get_next_sibling(c))
            cnt++;
        elem_child_count_set(html, (uint32_t)cnt);
        return;
    }
    body = h_create_unattached(b, b->frameset ? "frameset" : "body");
    if (!body) return;
    size_t elems = 0;
    LeptrisNodeRef last = NULL;
    for (LeptrisNodeRef c = rest; c; ) {
        LeptrisNodeRef next = leptris_node_get_next_sibling(c);
        int ty = leptris_node_get_type(c);
        if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
            leptris_element_set_parent((LeptrisElement)c, body);
            elems++;
        } else if (ty == LEPTRIS_NODE_TYPE_TEXT) {
            leptris_textnode_set_parent((LeptrisTextNode*)c, body);
        } else if (ty == LEPTRIS_NODE_TYPE_COMMENT) {
            leptris_comment_set_parent((LeptrisCommentNode*)c, body);
        } else if (ty == LEPTRIS_NODE_TYPE_CDATA) {
            leptris_cdata_set_parent((LeptrisCDATANode*)c, body);
        } else if (ty == LEPTRIS_NODE_TYPE_PI) {
            leptris_pi_set_parent((LeptrisPINode*)c, body);
        }
        last = c;
        c = next;
    }
    leptris_elem_set_first_child(body, rest);
    elem_child_count_set(body, (uint32_t)elems);
    if (last) leptris_node_set_next_sibling(last, NULL);
    /* html's chain is now exactly [prefix?, head?, suffix?, body]
     * — the rest left html when it moved into body. */
    if (suffix_first) {
        leptris_node_set_next_sibling(suffix_last, (LeptrisNodeRef)body);
        if (head_spliced)
            leptris_node_set_next_sibling(
                (LeptrisNodeRef)html_first_new, suffix_first);
        else if (prefix_last)
            leptris_node_set_next_sibling(prefix_last, suffix_first);
        else
            leptris_elem_set_first_child(html, suffix_first);
    } else if (head_spliced) {
        leptris_node_set_next_sibling((LeptrisNodeRef)html_first_new,
                                      (LeptrisNodeRef)body);
    } else if (prefix_last) {
        leptris_node_set_next_sibling(prefix_last, (LeptrisNodeRef)body);
    } else {
        leptris_elem_set_first_child(html, (LeptrisNodeRef)body);
    }
    /* After-body tail: html children AFTER the body. */
    if (after_tail) {
        leptris_node_set_next_sibling((LeptrisNodeRef)body, after_tail);
        for (LeptrisNodeRef t2 = after_tail; t2; ) {
            LeptrisNodeRef tn = leptris_node_get_next_sibling(t2);
            if (leptris_node_get_type(t2) == LEPTRIS_NODE_TYPE_COMMENT)
                leptris_comment_set_parent((LeptrisCommentNode*)t2, html);
            else if (leptris_node_get_type(t2) == LEPTRIS_NODE_TYPE_PI)
                leptris_pi_set_parent((LeptrisPINode*)t2, html);
            else
                leptris_element_set_parent((LeptrisElement)t2, html);
            elem_child_count_inc(html);
            t2 = tn;
        }
    }
    leptris_element_set_parent(body, html);
    elem_child_count_set(html, (uint32_t)prefix_count);
    if (suffix_first)
        for (LeptrisNodeRef s2 = suffix_first; s2 && s2 != (LeptrisNodeRef)body;
             s2 = leptris_node_get_next_sibling(s2))
            elem_child_count_inc(html);
    if (head_spliced) elem_child_count_inc(html);
    elem_child_count_inc(html);
}

/* ---- tokenizer ---- */
/* #1218 slice 2: build a text node for the run [s, e). Clean runs
 * (no '&', no NUL) borrow the doc-owned input copy in place — the
 * terminator byte (the '<' the dispatcher already consumed, or the
 * buffer's own EOF NUL) becomes the content terminator: zero
 * copies. Entity- or NUL-bearing runs take the decode path. */
static LeptrisTextNode* h_text_node(HBuilder* b, const char* s,
                                    const char* e) {
    size_t len = (size_t)(e - s);
    if (b->owned && len && !memchr(s, '&', len) &&
        !memchr(s, '\0', len)) {
        /* 13.2.6.4.7: non-whitespace text clears frameset-ok —
         * the decode path scans the decoded string; the borrow
         * path scans the raw run (identical for entity-free
         * runs; FFFD in body counts as non-ws, :21). */
        if (b->whatwg && b->frameset_ok && h_template_idx(b) < 0) {
            for (const char* c = s; c < e; c++) {
                if ((unsigned char)c[0] == 0xEF && c + 2 < e &&
                    (unsigned char)c[1] == 0xBF &&
                    (unsigned char)c[2] == 0xBD) {
                    b->frameset_ok = 0;
                    break;
                }
                if (!h_is_ws(*c)) {
                    b->frameset_ok = 0;
                    break;
                }
            }
        }
        *(char*)e = '\0';
        return leptris_text_create_borrowed(s, len, b->pool, b->doc);
    }
    size_t dlen = 0;
    char* dec = h_decode_text(b, s, e, &dlen);
    if (!dec || !*dec) return NULL;
    return leptris_text_create(dec, dlen, b->pool, b->doc);
}

/* #1771: record one §13.2.5 parse-error token. Code is the spec
 * token name; `off` is the byte offset into the owned input.
 * Line/column are computed with a forward-only line memo (lint
 * volumes are ordered, so the walk amortizes). No-op unless the
 * option bit is set — the tree construction stays exactly as
 * fast without it. */
#if defined(__GNUC__)
static void h_diag(HBuilder* b, const char* code, size_t off,
                   const char* fmt, ...)
    __attribute__((format(printf, 4, 5)));
#endif
static void h_diag(HBuilder* b, const char* code, size_t off,
                   const char* fmt, ...) {
    if (!b->collect_errors || !b->doc) return;
    if (off > b->input_len) off = b->input_len;
    int line = b->err_line_memo, col = 1;
    size_t from = b->err_line_memo_off;
    if (off < from) { from = 0; line = 1; }
    for (size_t i = from; i < off; i++) {
        if (b->input_base[i] == '\n') { line++; col = 1; }
        else col++;
    }
    b->err_line_memo = line;
    b->err_line_memo_off = off;
    char detail[192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(detail, sizeof(detail), fmt, ap);
    va_end(ap);
    leptris_diag_emit_code(&b->doc->parse_diags, &b->doc->parse_diag_count,
                           &b->doc->parse_diag_cap, LEPTRIS_DIAG_RECOVER,
                           code, line, col, "%s", detail);
}

/* #1771 verdict slice: a non-whitespace character run while the
 * doctype-less initial insertion mode is still open is the spec's
 * expected-doctype-but-got-chars (13.2.6.4.1). Judged once per run
 * here — ahead of the per-path flush/drop decisions, so dropped or
 * re-parented text still reports. */
static void h_initial_chars_diag(HBuilder* b, const char* from,
                                 const char* to) {
    for (const char* c = from; c < to; c++)
        if (*c && !h_is_ws(*c)) {
            h_diag(b, "expected-doctype-but-got-chars",
                   (size_t)(from - b->input_base),
                   "characters in the initial insertion mode");
            return;
        }
}

/* Customizable-select selectedcontent mirroring (WHATWG): the
 * selectedcontent element inside a select's button mirrors the
 * children of the selected option (first option with a `selected`
 * attribute, else the first option). The parser performs this at
 * the end of tree construction (webkit02.dat:45-48). */
static const char* h_attr_value_ci(LeptrisElement e, const char* want) {
    for (LeptrisAttribute a = leptris_element_first_attribute(e); a;
         a = leptris_attribute_next(a)) {
        const char* n = leptris_attribute_get_name(a);
        if (n && h_ieq_raw(n, want))
            return leptris_attribute_get_value(e, a);
    }
    return NULL;
}

static LeptrisElement h_find_descendant_elem(LeptrisElement e,
                                              const char* name) {
    if (!e) return NULL;
    for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)e);
         c; c = leptris_node_next_sibling(c)) {
        if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT)
            continue;
        LeptrisElement ce = (LeptrisElement)c;
        const char* cn = leptris_element_name(ce);
        if (cn && strcmp(cn, name) == 0) return ce;
        LeptrisElement d = h_find_descendant_elem(ce, name);
        if (d) return d;
    }
    return NULL;
}

static LeptrisNodeRef h_clone_node_tree(LeptrisDocument doc,
                                        LeptrisMemoryPool* pool,
                                        LeptrisNodeRef src) {
    if (!src) return NULL;
    int ty = leptris_node_get_type(src);
    if (ty == LEPTRIS_NODE_TYPE_TEXT || ty == LEPTRIS_NODE_TYPE_CDATA) {
        const char* t = leptris_text_node_get_content(src);
        if (!t) t = "";
        return (LeptrisNodeRef)leptris_text_create(t, strlen(t), pool, doc);
    }
    if (ty == LEPTRIS_NODE_TYPE_COMMENT) {
        const char* t = leptris_comment_node_get_content(src);
        if (!t) t = "";
        LeptrisCommentNode* c = leptris_comment_create(t, strlen(t), pool);
        if (c) c->owner_doc = doc;
        return (LeptrisNodeRef)c;
    }
    if (ty == LEPTRIS_NODE_TYPE_PI) {
        const char* tg = leptris_pi_node_get_target(src);
        const char* da = leptris_pi_node_get_data(src);
        return leptris_pi_node_create(doc, tg ? tg : "", da ? da : "");
    }
    if (ty == LEPTRIS_NODE_TYPE_ELEMENT) {
        LeptrisElement se = (LeptrisElement)src;
        const char* name = leptris_element_name(se);
        if (!name) return NULL;
        LeptrisElement e = leptris_element_create_with_view(
            leptris_sv_from_cstr(name), pool);
        if (!e) return NULL;
        leptris_root_doc_register(e, doc);
        for (LeptrisAttribute a = leptris_element_first_attribute(se); a;
             a = leptris_attribute_next(a)) {
            const char* an = leptris_attribute_get_name(a);
            const char* av = leptris_attribute_get_value(se, a);
            if (an)
                leptris_element_add_attribute(
                    e, leptris_sv_from_cstr(an),
                    leptris_sv_from_cstr(av ? av : ""), pool);
        }
        for (LeptrisNodeRef c = leptris_node_first_child(src); c;
             c = leptris_node_next_sibling(c)) {
            LeptrisNodeRef cl = h_clone_node_tree(doc, pool, c);
            if (cl) leptris_element_append_child_internal_doc(e, cl, doc);
        }
        return (LeptrisNodeRef)e;
    }
    return NULL;
}

static void h_sync_selectedcontent(LeptrisDocument doc,
                                   LeptrisMemoryPool* pool,
                                   LeptrisElement e, int depth) {
    if (!e || depth > 256) return;
    const char* en = leptris_element_name(e);
    if (en && strcmp(en, "select") == 0) {
        LeptrisElement sc = h_find_descendant_elem(e, "selectedcontent");
        LeptrisElement first_opt = NULL, selected_opt = NULL;
        for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)e);
             c; c = leptris_node_next_sibling(c)) {
            if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT)
                continue;
            LeptrisElement ce = (LeptrisElement)c;
            const char* cn = leptris_element_name(ce);
            if (!cn || strcmp(cn, "option") != 0) continue;
            if (!first_opt) first_opt = ce;
            if (h_attr_value_ci(ce, "selected")) selected_opt = ce;
        }
        LeptrisElement opt = selected_opt ? selected_opt : first_opt;
        if (sc && opt) {
            leptris_element_remove_children(sc);
            for (LeptrisNodeRef c = leptris_node_first_child(
                     (LeptrisNodeRef)opt);
                 c; c = leptris_node_next_sibling(c)) {
                LeptrisNodeRef cl = h_clone_node_tree(doc, pool, c);
                if (cl)
                    leptris_element_append_child_internal_doc(sc, cl, doc);
            }
        }
    }
    for (LeptrisNodeRef c = leptris_node_first_child((LeptrisNodeRef)e);
         c; c = leptris_node_next_sibling(c)) {
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT)
            h_sync_selectedcontent(doc, pool, (LeptrisElement)c,
                                   depth + 1);
    }
}

static LeptrisDocument html_parse_shared(
    const char* buf, size_t len, LeptrisStatus* status, int whatwg,
    LeptrisParseFlags flags) {
    if (status) *status = LEPTRIS_OK;
    if (!buf) {
        if (status) *status = LEPTRIS_ERROR_NULL_ARG;
        return NULL;
    }
    /* #1218: size the arena span from the input up front — the
     * HTML tree expands ~8x (nodes + attributes + the owned input
     * copy), and an undersized span spills later allocations into
     * extension blocks in a different malloc region, pushing every
     * borrowed pointer out of the int32 compact range (measured
     * 776k overflow-table inserts on the 2.6 MB table shape). */
    struct leptris_document* doc =
        (struct leptris_document*)leptris_document_create_with_arena_size(
            len * 10 + (1u << 18));
    if (!doc) {
        if (status) *status = LEPTRIS_ERROR_MEMORY;
        return NULL;
    }
    /* #1309: HTML documents serialize with the HTML method by
     * default (libxml2/Nokogiri behavior) — <br>, not <br/>. */
    doc->html_mode = 1;
    HBuilder b;
    memset(&b, 0, sizeof(b));
    b.quirks = 1;   /* no doctype => quirks mode */
    b.frameset_ok = 1;
    b.doc = doc;
    b.pool = doc->pool;
    b.whatwg = whatwg;
    b.collect_errors =
        (flags & LEPTRIS_PARSE_COLLECT_HTML_ERRORS) ? 1 : 0;
    b.whatwg_head_set = whatwg;
    b.whatwg_foster = whatwg;
    b.whatwg_adopt = whatwg;
    /* #1218 slice 2: one copy of the input into document memory.
     * Clean text runs borrow this copy in place (the terminator
     * byte becomes their NUL) instead of a pool alloc + memcpy
     * per text node — the pugi-style in-place model. */
    char* owned = (char*)leptris_pool_alloc(b.pool, len + 1);
    if (!owned) {
        if (status) *status = LEPTRIS_ERROR_MEMORY;
        leptris_document_free(doc);
        return NULL;
    }
    memcpy(owned, buf, len);
    owned[len] = '\0';
    /* #1771: the lint channel's offset base — after `owned` exists. */
    b.input_base = owned;
    b.input_len = len;
    b.err_line_memo = 1;
    b.owned = owned;
    h_id_luts_init();

    const char* p = owned;
    const char* end = owned + len;
    const char* text = p;   /* pending text run start */

    while (p < end) {
        /* Lever 1 (TODO.max-perf): memchr skips text runs at
         * libc SIMD speed instead of a per-byte loop. */
        const void* lt = memchr(p, '<', (size_t)(end - p));
        if (!lt) break;
        p = (const char*)lt;

        /* Classify the markup construct. */
        if (p + 1 >= end) { p++; continue; }
        char k1 = p[1];

        /* #1771: judge a pending character run against the
         * doctype-less initial mode before any branch flushes or
         * drops it (expected-doctype-but-got-chars). */
        if (b.whatwg && !b.left_initial && !doc->doctype && text < p)
            h_initial_chars_diag(&b, text, p);

        if (k1 == '!') {
            /* Flush pending text first. */
            if (text < p) {
                size_t dlen = 0;
                LeptrisTextNode* t = h_text_node(&b, text, p);
                if (t) {
                    h_reconstruct(&b);
                    h_append(&b, (LeptrisNodeRef)t);
                }
            }
            if (p + 3 < end && p[2] == '-' && p[3] == '-') {
                /* #659 WHATWG 12.2.5.5x: comments close at -->
                 * OR the abrupt form --!>; unterminated comments
                 * run to EOF (data verbatim). <!--> and <!--->
                 * are empty comments. */
                const char* cs = p + 4;
                const char* ce = cs;
                size_t cclose = 0;   /* close-marker length */
                if (cs < end && *cs == '>') {
                    cclose = 1;   /* <!--> */
                } else if (cs + 1 < end && cs[0] == '-' &&
                           cs[1] == '>') {
                    cclose = 2;   /* <!---> */
                } else {
                    while (ce + 3 <= end) {
                        if (ce[0] == '-' && ce[1] == '-') {
                            if (ce[2] == '>') {
                                cclose = 3;
                                break;
                            }
                            if (ce + 3 < end && ce[2] == '!' &&
                                ce[3] == '>') {
                                cclose = 4;   /* --!> */
                                break;
                            }
                        }
                        ce++;
                    }
                    if (!cclose) ce = end;   /* unterminated */
                }
                size_t clen = cclose
                                  ? (size_t)(ce - cs)
                                  : (size_t)(end - cs);
                if (!cclose) {
                    /* Tokenizer EOF states: a trailing "--" is
                     * comment-end-double-dash (tests2:59), anything
                     * else is a plain eof-in-comment (tests2:35/43). */
                    if (b.whatwg) {
                        int dd = clen >= 2 && cs[clen - 1] == '-' &&
                                 cs[clen - 2] == '-';
                        h_diag(&b,
                               dd ? "eof-in-comment-double-dash"
                                  : "eof-in-comment",
                               (size_t)(end - b.input_base),
                               "comment reaches end of input");
                    }
                    /* Unterminated at EOF: html5lib drops the
                     * trailing dash run (tests2:59: <!--x-- keeps
                     * data "x"). */
                    while (clen > 0 && cs[clen - 1] == '-')
                        clen--;
                }
                p = cclose ? ce + cclose : end;
                LeptrisCommentNode* c = leptris_comment_create(
                    cs, clen, b.pool);
                if (c) {
                    c->owner_doc = doc;
                    if (b.whatwg && !b.left_initial) {
                        /* Initial mode: a Document-level child. */
                        if (b.prolog_tail)
                            leptris_node_set_next_sibling(
                                b.prolog_tail, (LeptrisNodeRef)c);
                        else
                            b.prolog_head = (LeptrisNodeRef)c;
                        b.prolog_tail = (LeptrisNodeRef)c;
                    } else if (b.after_body && !b.after_body_done &&
                               b.after_html) {
                                                /* Past </html>: the comment is a DOCUMENT
                         * epilog node (webkit01:22/23/25/26/28,
                         * tests18:34). */
                        if (!b.epilog_first)
                            b.epilog_first = (LeptrisNodeRef)c;
                        else
                            leptris_node_set_next_sibling(
                                b.epilog_last, (LeptrisNodeRef)c);
                        b.epilog_last = (LeptrisNodeRef)c;
                    } else if (b.after_body && b.after_body_done) {
                                                /* In-body mode restored by non-ws text:
                         * the comment is body content - freeze
                         * that decision NOW (a later </html>
                         * resets the done flag before the commit
                         * split runs; webkit01:25/26). */
                        b.ab_body_last = (LeptrisNodeRef)c;
                        h_append(&b, (LeptrisNodeRef)c);
                    } else if (b.after_body && !b.after_body_done &&
                               b.depth > 0 && b.html_tag_seen) {
                                                /* #659 after body / after after body, into
                         * the EXPLICIT root: the commit split peels
                         * the comment to the html level AFTER the
                         * body (webkit01:22/23/27/28). */
                        h_append(&b, (LeptrisNodeRef)c);
                    } else if (b.after_body && !b.after_body_done) {
                                                /* Synthesized-root docs: the comment rides
                         * the top chain; the commit split peels it
                         * to the html level after the body
                         * (tests19:21, tests1:34). */
                        h_top_append(&b, (LeptrisNodeRef)c);
                    } else if (b.after_body && !b.after_body_done &&
                               b.depth > 0) {
                        /* #659 after body / after after body: the
                         * comment lands in the open html - the
                         * commit split peels it to the html level
                         * AFTER the body (webkit01:22/23/25/26/27/28,
                         * tests19:21) unless non-ws text restored
                         * "in body" mode, where the whole rest
                         * becomes body content (webkit01:24/25/26's
                         * post-"x" comments). */
                        h_append(&b, (LeptrisNodeRef)c);
                    } else {
                        h_append(&b, (LeptrisNodeRef)c);
                    }
                }
            } else {
                /* First <!doctype ...> is recorded on the document
                 * (name + legacy PUBLIC/SYSTEM ids), like the XML
                 * path; later ones and other <!...> constructs are
                 * just skipped. */
                const char* q = p + 2;
                /* A DOCTYPE keyword outside the initial mode is a
                 * parse error and the WHOLE token is ignored -
                 * never a bogus comment (domjs-unsafe:44:
                 * <svg><!DOCTYPE html></svg> keeps svg empty). */
                int dt_kw = (end - q >= 7);
                if (dt_kw) {
                    static const char dtkw[] = "doctype";
                    for (int i = 0; i < 7; i++)
                        if (h_lower(q[i]) != dtkw[i]) {
                            dt_kw = 0;
                            break;
                        }
                }
                if (dt_kw && (doc->doctype || b.left_initial ||
                              h_in_head_noscript(&b))) {
                    h_diag(&b, "unexpected-doctype",
                           (size_t)(p - b.input_base),
                           "DOCTYPE token outside the initial mode "
                           "is ignored");
                    while (q < end && *q != '>') q++;
                    p = (q < end) ? q + 1 : end;
                    text = p;
                    continue;
                }
                int is_dt = 0;
                /* 13.2.6.4.x: a DOCTYPE token outside the INITIAL
                 * insertion mode is a parse error and is IGNORED —
                 * a first doctype after any tag/text never becomes
                 * the document doctype (domjs-unsafe:28-34,
                 * 42-43). */
                if (end - q >= 7 && !doc->doctype && !b.left_initial &&
                    !h_in_head_noscript(&b)) {
                    static const char kw[] = "doctype";
                    is_dt = 1;
                    for (int i = 0; i < 7; i++) {
                        if (h_lower(q[i]) != kw[i]) {
                            is_dt = 0;
                            break;
                        }
                    }
                }
                if (is_dt) {
                    q += 7;
                    /* Tokenizer: need-space-after-doctype when the
                     * keyword is not followed by whitespace
                     * (doctype01:3, tests2:26-28). */
                    if (b.whatwg && q < end && *q != '>' && !h_is_ws(*q))
                        h_diag(&b, "need-space-after-doctype",
                               (size_t)(q - b.input_base),
                               "no space after <!doctype");
                    while (q < end && h_is_ws(*q)) q++;
                    const char* nstart = q;
                    while (q < end && !h_is_ws(*q) && *q != '>') q++;
                    size_t nlen = (size_t)(q - nstart);

                    /* Legacy external ids: SYSTEM "sys" or
                     * PUBLIC "pub" ["sys"] (a PUBLIC id may be
                     * followed directly by a second quoted string,
                     * or optionally by SYSTEM + quoted string).
                     * WHATWG tokenizer: the keyword must end at
                     * whitespace followed by a quoted string; any
                     * unexpected character aborts identifier
                     * parsing (already-parsed public id is kept,
                     * system id stays empty). */
                    char pub[256] = {0};
                    char sys[256] = {0};
                    const char* s = q;
                    int expect = 0;   /* 0 start, 1 public, 2 system */
                    int aborted = 0;
                    while (!aborted && s < end && *s != '>') {
                        if (h_is_ws(*s)) {
                            s++;
                            continue;
                        }
                        int kw_len = 0;
                        if (expect == 0 && end - s >= 7) {
                            int pub_kw = 1, sys_kw = 1;
                            static const char pkw[] = "public";
                            static const char skw[] = "system";
                            for (int i = 0; i < 6; i++) {
                                if (h_lower(s[i]) != pkw[i]) pub_kw = 0;
                                if (h_lower(s[i]) != skw[i]) sys_kw = 0;
                            }
                            if (!h_is_ws(s[6]) && s[6] != '"' &&
                                s[6] != '\'') {
                                pub_kw = 0;
                                sys_kw = 0;
                            }
                            if (pub_kw) {
                                expect = 1;
                                kw_len = 6;
                            } else if (sys_kw) {
                                expect = 2;
                                kw_len = 6;
                            }
                        } else if (expect == 2 && end - s >= 7) {
                            static const char skw[] = "system";
                            int sys_kw = 1;
                            for (int i = 0; i < 6; i++)
                                if (h_lower(s[i]) != skw[i]) sys_kw = 0;
                            if (sys_kw && (h_is_ws(s[6]) || s[6] == '"' ||
                                           s[6] == '\''))
                                kw_len = 6;
                        }
                        if (kw_len) {
                            s += kw_len;
                            continue;
                        }
                        if ((expect == 1 || expect == 2) &&
                            (*s == '"' || *s == '\'')) {
                            char quote = *s++;
                            const char* vs = s;
                            while (s < end && *s != quote) s++;
                            if (s >= end) {
                                /* Unterminated identifier: drop. */
                                aborted = 1;
                                break;
                            }
                            size_t vl = (size_t)(s - vs);
                            s++;
                            if (expect == 1 && !pub[0] &&
                                vl < sizeof(pub)) {
                                memcpy(pub, vs, vl);
                                pub[vl] = 0;
                                expect = 2;   /* second quote = system */
                            } else if (expect == 2 && !sys[0] &&
                                       vl < sizeof(sys)) {
                                memcpy(sys, vs, vl);
                                sys[vl] = 0;
                                expect = 0;
                            }
                            continue;
                        }
                        aborted = 1;
                    }
                    while (q < end && *q != '>') q++;
                    p = (q < end) ? q + 1 : end;

                    /* `>` right after the keyword still emits a
                     * doctype - with an EMPTY name (13.2.5 "missing-
                     * doctype-name", doctype01.dat:4/5). WHATWG
                     * mode only; html4 keeps the drop. */
                    /* #1771: html5lib's BeforeHtml processDoctype —
                     * name != html, a public id, or a system id other
                     * than about:legacy-compat is unknown-doctype. */
                    if (b.whatwg) {
                        size_t ln = nlen;
                        int name_html = (ln == 4);
                        for (int i = 0; name_html && i < 4; i++)
                            if (h_lower(nstart[i]) != "html"[i])
                                name_html = 0;
                        if (!name_html || pub[0] ||
                            (sys[0] && strcmp(sys, "about:legacy-compat") != 0))
                            h_diag(&b, "unknown-doctype",
                                   (size_t)(nstart - b.input_base),
                                   "unknown DOCTYPE shape");
                    }
                    if (nlen || b.whatwg) {
                        /* WHATWG lowercases the doctype name;
                         * libxml2 (the html4/parity mode) preserves
                         * the case as written. */
                        const char* dname = nstart;
                        char lname[64];
                        if (b.whatwg_head_set) {
                            size_t ln = nlen;
                            if (ln >= sizeof(lname)) ln = sizeof(lname) - 1;
                            for (size_t i = 0; i < ln; i++)
                                lname[i] = h_lower(nstart[i]);
                            lname[ln] = 0;
                            dname = lname;
                            nlen = ln;
                        }
                        LeptrisDoctypeNode* dt = leptris_doctype_create(
                            dname, nlen, b.pool);
                        if (dt) {
                            if (pub[0])
                                leptris_doctype_set_public_id(
                                    dt, pub, b.pool);
                            if (sys[0])
                                leptris_doctype_set_system_id(
                                    dt, sys, b.pool);
                            doc->doctype = dt;
                            if (b.whatwg) {
                                int name_html_q = nlen == 4;
                                for (size_t i = 0; name_html_q && i < 4;
                                     i++)
                                    if (h_lower(nstart[i]) != "html"[i])
                                        name_html_q = 0;
                                int q2 = 1;
                                if (name_html_q && !pub[0] &&
                                    (!sys[0] ||
                                     strcmp(sys,
                                            "about:legacy-compat") == 0))
                                    q2 = 0;   /* standards doctype */
                                /* XHTML 1.0 Frameset/Transitional with a
                                 * system id is limited-quirks: closes p
                                 * before table (quirks01:1). */
                                if (pub[0] && sys[0]) {
                                    static const char xf[] =
                                        "-//w3c//dtd xhtml 1.0 frameset//";
                                    static const char xt[] =
                                        "-//w3c//dtd xhtml 1.0 transitional//";
                                    int ok = 1;
                                    for (size_t i = 0; i < 32; i++)
                                        if (h_lower(pub[i]) != xf[i]) {
                                            ok = 0;
                                            break;
                                        }
                                    if (!ok) {
                                        ok = 1;
                                        for (size_t i = 0; i < 36; i++)
                                            if (h_lower(pub[i]) != xt[i]) {
                                                ok = 0;
                                                break;
                                            }
                                    }
                                    if (ok) q2 = 0;
                                }
                                b.quirks = q2;
                            }
                        }
                    }
                    text = p;
                    continue;
                }
                /* #659: CDATA in foreign content is TEXT (raw, no
                 * entity decoding); in HTML content it stays the
                 * bogus-comment skip below. */
                /* The opener must fully match AND fit: the fuzzer
                 * (hardening C1 #2051, fuzz_html) drove a 3-byte "<!x" in
                 * foreign content here — cs = p + 9 wrapped past end
                 * and clen went negative (ASAN negative-size-param in
                 * leptris_text_create). HTML5 §13.2.5.42: only a
                 * real "<![CDATA[" opener is a CDATA section in
                 * foreign content; every other "<!" is the
                 * bogus-comment path below. */
                if (b.whatwg && b.depth > 0 &&
                    b.open_ns[b.depth - 1] != H_NS_HTML &&
                    end - p >= 9 && memcmp(p, "<![CDATA[", 9) == 0) {
                    const char* cs = p + 9;   /* past "<![CDATA[" */
                    const char* ce = cs;
                    while (ce + 3 <= end && !(ce[0] == ']' &&
                                              ce[1] == ']' &&
                                              ce[2] == '>'))
                        ce++;
                    size_t clen = (ce + 3 <= end)
                                      ? (size_t)(ce - cs)
                                      : (size_t)(end - cs);
                    if (clen) {
                        /* NUL in foreign CDATA: U+FFFD in a foreign
                         * element; dropped under an HTML integration
                         * point (foreignObject/title/desc/mtext),
                         * which uses body character-token rules. */
                        int drop_nul = !h_top_foreign(&b);
                        size_t nuls = 0;
                        for (const char* c2 = cs; c2 < cs + clen; c2++)
                            if (*c2 == '\0') nuls++;
                        if (nuls) {
                            char* buf = (char*)leptris_pool_alloc(
                                b.pool, clen + 2 * nuls + 1);
                            if (buf) {
                                size_t o = 0;
                                for (const char* c2 = cs;
                                     c2 < cs + clen; c2++) {
                                    if (*c2 == '\0') {
                                        if (drop_nul) continue;
                                        buf[o++] = (char)0xEF;
                                        buf[o++] = (char)0xBF;
                                        buf[o++] = (char)0xBD;
                                    } else {
                                        buf[o++] = *c2;
                                    }
                                }
                                if (o) {
                                    buf[o] = 0;
                                    LeptrisTextNode* t =
                                        leptris_text_create(
                                            buf, o, b.pool, b.doc);
                                    if (t)
                                        h_append(&b,
                                                 (LeptrisNodeRef)t);
                                }
                            }
                        } else {
                            LeptrisTextNode* t = leptris_text_create(
                                cs, clen, b.pool, b.doc);
                            if (t) h_append(&b, (LeptrisNodeRef)t);
                        }
                    }
                    p = (ce + 3 <= end) ? ce + 3 : end;
                } else {
                    /* Tokenizer markup-declaration-open: "<!" that
                     * is neither a comment nor DOCTYPE (and, in
                     * HTML content, not CDATA) reports
                     * expected-dashes-or-doctype (tests10:2:
                     * <![CDATA[a]]> outside foreign content). */
                    if (b.whatwg)
                        h_diag(&b, "expected-dashes-or-doctype",
                               (size_t)(p - b.input_base),
                               "<! markup declaration");
                    /* CDATA-ish bogus: skip to '>'. WHATWG makes
                     * it a bogus comment (tests1:42-49) — except
                     * doctype-shaped constructs, which the
                     * head-noscript/second-doctype rules ignore
                     * (noscript01:1); the html4 entry keeps the
                     * libxml2 drop. */
                    const char* q2 = p + 2;
                    while (q2 < end && *q2 != '>') q2++;
                    int dt_shaped = end - (p + 2) >= 7;
                    if (dt_shaped) {
                        static const char kw[] = "doctype";
                        for (int i = 0; i < 7; i++)
                            if (h_lower(p[2 + i]) != kw[i])
                                dt_shaped = 0;
                    }
                    if (b.whatwg && !dt_shaped) {
                        h_bogus_comment(&b, p + 2,
                                        (size_t)(q2 - (p + 2)));
                    }
                    p = (q2 < end) ? q2 + 1 : end;
                }
            }
            text = p;
            continue;
        }

        if (k1 == '/') {
            /* #659 WHATWG tokenizer tails: EOF right after "</"
             * emits the two characters as text (eof-before-tag-
             * name — h_append's own non-ws check leaves the
             * initial mode); an invalid first tag-name char makes
             * a bogus comment BEFORE the mode flip, so it rides
             * the document prolog like any initial-mode comment
             * (tests1:38-49). html4 keeps its shape. */
            {
                const char* ns2 = p + 2;
                if (b.whatwg && ns2 >= end) {
                    /* Tokenizer: EOF in the tag-open state emits
                     * expected-closing-tag-but-got-eof and the two
                     * characters as text (tests1:38); in the
                     * initial mode that text also reports the
                     * missing doctype. */
                    h_diag(&b, "expected-closing-tag-but-got-eof",
                           (size_t)(p - b.input_base),
                           "end tag at end of input");
                    if (!b.left_initial && !doc->doctype)
                        h_diag(&b, "expected-doctype-but-got-chars",
                               (size_t)(p - b.input_base),
                               "characters in the initial mode");
                    if (text < p) {
                        LeptrisTextNode* t =
                            h_text_node(&b, text, p);
                        if (t) h_append(&b, (LeptrisNodeRef)t);
                    }
                    LeptrisTextNode* t =
                        leptris_text_create("</", 2, b.pool, b.doc);
                    if (t) h_append(&b, (LeptrisNodeRef)t);
                    p = end;
                    text = p;
                    continue;
                }
                if (b.whatwg && !((*ns2 >= 'a' && *ns2 <= 'z') ||
                                  (*ns2 >= 'A' && *ns2 <= 'Z'))) {
                    if (text < p) {
                        LeptrisTextNode* t =
                            h_text_node(&b, text, p);
                        if (t) h_append(&b, (LeptrisNodeRef)t);
                    }
                    const char* q2 = ns2;
                    while (q2 < end && *q2 != '>') q2++;
                    h_diag(&b, "unexpected-character-in-tag",
                           (size_t)(ns2 - b.input_base),
                           "malformed tag construct became a bogus "
                           "comment");
                    h_bogus_comment(&b, ns2, (size_t)(q2 - ns2));
                    p = (q2 < end) ? q2 + 1 : end;
                    text = p;
                    continue;
                }
            }
            /* #659 eof-in-tag: an unterminated END tag at EOF is
             * dropped too (same 13.2.5.44 rule). */
            if (b.whatwg && !memchr(p, '>', (size_t)(end - p))) {
                h_diag(&b, "eof-in-tag", (size_t)(p - b.input_base),
                       "end tag at EOF is dropped");
                if (text < p) {
                    LeptrisTextNode* t = h_text_node(&b, text, p);
                    if (t) h_append(&b, (LeptrisNodeRef)t);
                }
                p = end;
                text = p;
                continue;
            }
            /* End tag: ends the initial insertion mode too. */
            if (b.whatwg && !b.left_initial && !doc->doctype)
                h_diag(&b, "expected-doctype-but-got-end-tag",
                       (size_t)(p - b.input_base),
                       "end tag in the initial insertion mode");
            if (b.whatwg && !b.left_initial && text < p) {
                int ws_only = 1;
                for (const char* c = text; c < p; c++)
                    if (*c != 0 && !h_is_ws(*c)) { ws_only = 0; break; }
                if (ws_only) text = p;
            }
            b.left_initial = 1;
            /* End tag: name, then skip to '>'. */
            const char* ns = p + 2;
            const char* q = ns;
            while (q < end && !h_is_ws(*q) && *q != '>' && *q != '/') q++;
            size_t nlen = (size_t)(q - ns);
            /* Tokenizer: an end tag may carry attributes
             * syntactically (they are ignored at tree time, but
             * the token reports attributes-in-end-tag;
             * tests2:18's </b test<b ...>). A lone "/" before
             * ">" is the self-closing form, not an attribute. */
            {
                const char* tq = q;
                while (tq < end && h_is_ws(*tq)) tq++;
                if (tq < end && *tq != '>' &&
                    !(*tq == '/' && tq + 1 < end && tq[1] == '>'))
                    h_diag(&b, "attributes-in-end-tag",
                           (size_t)(tq - b.input_base),
                           "attributes in an end tag");
            }
            while (q < end && *q != '>') q++;
            if (q < end) q++;
            /* Flush pending text before closing. A
             * whitespace-only run in a table context skips the
             * reconstruct (13.2.6.4.9 - tricky01:6). */
            if (text < p) {
                LeptrisTextNode* t = h_text_node(&b, text, p);
                if (t) {
                    const char* c = leptris_text_get_content(t);
                    int tbl_ws = b.whatwg_foster &&
                                 b.depth > 0 &&
                                 h_id_table_ctx(
                                     b.open_id[b.depth - 1]);
                    if (tbl_ws)
                        for (const char* w2 = c; *w2; w2++)
                            if (*w2 != ' ' && *w2 != '\t' &&
                                *w2 != '\n' && *w2 != '\r') {
                                tbl_ws = 0;
                                break;
                            }
                    if (!tbl_ws) h_reconstruct(&b);
                    h_append(&b, (LeptrisNodeRef)t);
                }
            }
            /* #659 tests26:17-20 - an HTML end tag with the foreign
             * scope open that matches nothing in it pops the
             * foreign scope and reprocesses in body (13.2.6.5
             * any-other-end-tag); the body rules then apply to it
             * (</p> leaves an empty <p>, </br> acts as <br>). */
            if (b.whatwg && b.depth > 0 && nlen &&
                b.open_ns[b.depth - 1] != H_NS_HTML) {
                char lname0[24];
                size_t cl0 = nlen < sizeof(lname0) - 1
                                 ? nlen : sizeof(lname0) - 1;
                for (size_t i = 0; i < cl0; i++)
                    lname0[i] = h_lower(ns[i]);
                lname0[cl0] = 0;
                /* html5lib InForeignContent.processEndTag: an end
                 * tag that does not name the current foreign node
                 * reports before the walk (tests19:82: <math></p>). */
                {
                    const char* topn = leptris_element_name(
                        b.open[b.depth - 1]);
                    if (topn && !h_ieq_raw(topn, lname0))
                        h_diag(&b, "unexpected-end-tag",
                               (size_t)(p - b.input_base),
                               "</%s> in foreign content", lname0);
                }
                int match_foreign = 0, crossed_ip = 0;
                for (size_t d = b.depth; d > 0; d--) {
                    if (b.open_ns[d - 1] == H_NS_HTML) break;
                    /* Integration points are scope boundaries: an
                     * end tag beyond one belongs to the body rules
                     * (which scope-check and likely ignore it). */
                    if (h_is_int_point(&b, d - 1)) {
                        crossed_ip = 1;
                        break;
                    }
                    const char* on3 =
                        leptris_element_name(b.open[d - 1]);
                    if (on3 && h_ieq_raw(on3, lname0)) {
                        match_foreign = 1;
                        break;
                    }
                }
                if (!match_foreign && !crossed_ip &&
                    (strcmp(lname0, "br") == 0 ||
                     strcmp(lname0, "p") == 0)) {
                    /* Only </br>/</p> pop the foreign scope and
                     * reprocess in body (13.2.6.5); any other
                     * unmatched end tag is ignored - tests20:63's
                     * </svg> inside <annotation-xml> changes
                     * nothing. */
                    while (b.depth > 0 &&
                           b.open_ns[b.depth - 1] != H_NS_HTML &&
                           !h_is_int_point(&b, b.depth - 1))
                        b.depth--;
                }
            }
            /* #659 13.2.6.4.7: </br> acts as a <br> start tag with
             * its attributes DROPPED — at ANY depth, including
             * top level where nothing is open (webkit01:18/20). */
            if (b.whatwg && nlen == 2 && h_lower(ns[0]) == 'b' &&
                h_lower(ns[1]) == 'r') {
                /* br is not head-noscript content - the tag exits
                 * it and reprocesses via the head rules (implied
                 * body), so br lands in the BODY
                 * (noscript01:12). */
                if (h_in_head_noscript(&b)) b.depth--;
                h_open_element(&b, "br");
                if (b.depth > 0) b.depth--;   /* br is void */
                /* br IS body content - a stray </p> after this
                 * now inserts its empty <p> (tests1:110). */
                b.body_seen = 1;
                p = q;
                text = p;
                continue;
            }
            /* AfterAfterBody/AfterAfterFrameset processEndTag: ANY
             * end tag is a phase error, and the token is then
             * reprocessed in body — report once and fall through
             * with the phase flags cleared (tests19:43). */
            if (b.whatwg && b.after_html) {
                h_diag(&b, "expected-eof-but-got-end-tag",
                       (size_t)(p - b.input_base),
                       "end tag after </html>");
            }
            /* Stray end tags with no open stack. The raw-text family
             * completes during start-tag handling; void elements and
             * menuitem have no in-body end handler. html5lib's
             * endTagOther reports by phase: before-html is
             * end-tag-after-implied-root; AfterBody/AfterFrameset
             * and AfterAfter* have their own codes; InHead/InBody/
             * AfterHead report unexpected-end-tag. */
            if (b.whatwg && nlen && b.depth == 0) {
                char rn[16];
                size_t rl = nlen < sizeof(rn) - 1 ? nlen : sizeof(rn) - 1;
                for (size_t i = 0; i < rl; i++) rn[i] = h_lower(ns[i]);
                rn[rl] = 0;
                int stray = h_is_rawtext_name(rn) ||
                            (h_is_void(rn) && strcmp(rn, "br") != 0) ||
                            strcmp(rn, "menuitem") == 0;
                /* BeforeHtml endTagOther: every end tag other than
                 * head/body/html/br reports here (html5lib
                 * BeforeHtmlPhase; tests2:18's </b ...>). */
                int before_html = !b.top_tail && !b.head_tag_seen &&
                                  !b.body_seen && !b.body_tag_seen;
                int bb_exempt = strcmp(rn, "head") == 0 ||
                                strcmp(rn, "body") == 0 ||
                                strcmp(rn, "html") == 0 ||
                                strcmp(rn, "br") == 0;
                if (stray || (before_html && !bb_exempt)) {
                    const char* code = "unexpected-end-tag";
                    if (b.after_html)
                        code = "expected-eof-but-got-end-tag";
                    else if (b.after_body)
                        code = "unexpected-end-tag-after-body";
                    else if (b.frameset && b.after_frameset)
                        code = "unexpected-end-tag-after-frameset";
                    else if (b.frameset)
                        code = "unexpected-end-tag-in-frameset";
                    else if (before_html)
                        code = "unexpected-end-tag-before-html";
                    h_diag(&b, code, (size_t)(p - b.input_base),
                           "</%s> has no matching open element", rn);
                    p = q;
                    text = p;
                    continue;
                }
            }
            /* InHead/AfterHead endTagOther: a </p> before body
             * content is dropped with unexpected-end-tag and
             * inserts no empty p (tests19:3). Depth-0 only — the
             * in-body stray-p rule below owns the body phase. */
            if (b.whatwg && nlen == 1 && h_lower(ns[0]) == 'p' &&
                b.depth == 0 && !b.body_seen &&
                (b.head_tag_seen || b.head_end_seen) &&
                !b.frameset && !b.after_body && !b.after_html)
                h_diag(&b, "unexpected-end-tag",
                       (size_t)(p - b.input_base),
                       "</p> outside the body phase");
            /* BeforeHead endTagOther: before the head phase starts
             * (only the html element open), any end tag other than
             * head/body/html/br is end-tag-after-implied-root
             * (tests19:2: <html></p><!--foo-->). */
            if (b.whatwg && nlen && b.depth == 1 &&
                b.open_id[0] == h_id_html &&
                !b.head_tag_seen && !b.head_end_seen &&
                !b.body_seen && !b.body_tag_seen &&
                !b.frameset && !b.after_body && !b.after_html) {
                char* ph = h_pooled_lower(b.pool, ns, nlen);
                if (ph && strcmp(ph, "head") != 0 &&
                    strcmp(ph, "body") != 0 &&
                    strcmp(ph, "html") != 0 &&
                    strcmp(ph, "br") != 0) {
                    h_diag(&b, "end-tag-after-implied-root",
                           (size_t)(p - b.input_base),
                           "</%s> before the head phase", ph);
                    p = q;
                    text = p;
                    continue;
                }
            }
            if (nlen && (b.depth > 0 ||
                         (b.whatwg &&
                          ((nlen == 4 &&
                            (strncmp(ns, "body", 4) == 0 ||
                             strncmp(ns, "html", 4) == 0)) ||
                           (b.body_seen && nlen == 1 &&
                            h_lower(ns[0]) == 'p'))))) {
                /* Find the matching open element (nearest first);
                 * void-element end tags are ignored. */
                char lname[24];
                size_t cl = nlen < sizeof(lname) - 1
                                ? nlen : sizeof(lname) - 1;
                for (size_t i = 0; i < cl; i++)
                    lname[i] = h_lower(ns[i]);
                lname[cl] = 0;
                /* InBody endTagOther: a VOID element has no end
                 * handler, so a stray end tag reports
                 * unexpected-end-tag (tests25:15-20: </keygen>).
                 * </br> is endTagBr and acts as <br> above. */
                if (b.whatwg && h_is_void(lname) &&
                    strcmp(lname, "br") != 0) {
                    h_diag(&b, "unexpected-end-tag",
                           (size_t)(p - b.input_base),
                           "</%s> is a void element", lname);
                    p = q;
                    text = p;
                    continue;
                }
                if (!h_is_void(lname)) {
                    if (b.whatwg &&
                        strcmp(lname, "menuitem") == 0) {
                        /* Any-other-end-tag walk: close the
                         * menuitem through NON-SPECIAL elements
                         * (menuitem:10: <asdf></menuitem>x puts x
                         * at body); a SPECIAL element crossed
                         * ignores the tag (menuitem:8: x stays in
                         * the p). */
                        int msp = 0, implied_ok = 1;
                        for (size_t d2 = b.depth; d2 > 0; d2--) {
                            const char* on2 =
                                leptris_element_name(b.open[d2 - 1]);
                            if (!on2) break;
                            if (strcmp(on2, "menuitem") == 0) {
                                h_pop_to(&b, d2 - 1);
                                msp = 1;
                                break;
                            }
                            if (h_is_special_ww(on2)) break;
                            if (!h_is_implied_end_name(on2))
                                implied_ok = 0;
                        }
                        /* html5lib endTagOther reports in both
                         * shapes: the walk found the element but
                         * non-implied nodes sit above it, or the
                         * walk stopped at a special (stray). */
                        if (!msp)
                            h_diag(&b, "unexpected-end-tag",
                                   (size_t)(p - b.input_base),
                                   "</menuitem> is a stray end tag");
                        else if (!implied_ok)
                            h_diag(&b, "unexpected-end-tag",
                                   (size_t)(p - b.input_base),
                                   "</menuitem> with open elements above");
                        p = q;
                        text = p;
                        continue;
                    }
                    if (b.whatwg && strcmp(lname, "form") == 0) {
                        /* InTable endTagOther runs the body rule
                         * under table voodoo: both codes report
                         * (tests16:197: <form><table></form>). */
                        if (b.depth > 0 &&
                            h_id_table_ctx(b.open_id[b.depth - 1])) {
                            h_diag(&b,
                                   "unexpected-end-tag-implies-table-voodoo",
                                   (size_t)(p - b.input_base),
                                   "</form> inside a table");
                            h_diag(&b, "unexpected-end-tag",
                                   (size_t)(p - b.input_base),
                                   "</form> inside a table");
                        }
                        /* Vendored rule: </form> closes implied
                         * end-tag layers (option/optgroup/li/dd/
                         * dt/p), then pops the form ONLY when it
                         * is the current node - <form><div></form>
                         * keeps the form open (tests6:2); a bare
                         * <form></form> closes (tests2). */
                        while (b.depth > 0) {
                            const char* fn2 = leptris_element_name(
                                b.open[b.depth - 1]);
                            if (fn2 &&
                                (strcmp(fn2, "option") == 0 ||
                                 strcmp(fn2, "optgroup") == 0 ||
                                 strcmp(fn2, "li") == 0 ||
                                 strcmp(fn2, "dd") == 0 ||
                                 strcmp(fn2, "dt") == 0 ||
                                 strcmp(fn2, "p") == 0)) {
                                b.depth--;
                                continue;
                            }
                            break;
                        }
                        if (h_template_idx(&b) >= 0) {
                            /* With a template on the stack the end
                             * tag pops through the form pointer
                             * (template.dat:124). */
                            for (size_t d2 = b.depth; d2 > 0; d2--) {
                                const char* ft = leptris_element_name(
                                    b.open[d2 - 1]);
                                if (ft && strcmp(ft, "form") == 0) {
                                    b.depth = d2 - 1;
                                    break;
                                }
                            }
                        } else if (b.depth > 0) {
                            const char* ft = leptris_element_name(
                                b.open[b.depth - 1]);
                            if (ft && strcmp(ft, "form") == 0)
                                b.depth--;
                        }
                        b.form_open = 0;
                        p = q;
                        text = p;
                        continue;
                    }
                    /* #659 (WHATWG): heading end tags pop through
                     * the NEAREST heading (any h1-h6), not just
                     * the same name — the rest is normal matching. */
                    if (b.whatwg && h_is_heading(lname)) {
                        int popped = 0;
                        for (size_t d = b.depth; d > 0; d--) {
                            const char* hn =
                                leptris_element_name(b.open[d - 1]);
                            if (hn && h_is_heading(hn)) {
                                /* html5lib endTagHeading: after the
                                 * implied-end pass, a current
                                 * heading of a different name makes
                                 * the close too early (tests19:24:
                                 * </h2> over an open h3), and so
                                 * does a non-implied element above
                                 * the heading. */
                                int early = strcmp(hn, lname) != 0;
                                for (size_t k = d; k < b.depth; k++) {
                                    const char* an2 = leptris_element_name(
                                        b.open[k]);
                                    if (an2 &&
                                        b.open_ns[k] == H_NS_HTML &&
                                        !h_is_implied_end_name(an2)) {
                                        early = 1;
                                        break;
                                    }
                                }
                                if (early)
                                    h_diag(&b, "end-tag-too-early",
                                           (size_t)(p - b.input_base),
                                           "</%s> closes <%s> early",
                                           lname, hn);
                                h_pop_to(&b, d - 1);
                            /* Old-suite rule (tests1:21/91):
                             * </table> also closes open
                             * formatting elements that sit BELOW
                             * the table on the stack - content
                             * after it lands in the container
                             * (b wraps the table; X lands in the
                             * body). */
                            if (b.whatwg &&
                                strcmp(lname, "table") == 0) {
                                while (b.depth > 0) {
                                    const char* fn3 =
                                        leptris_element_name(
                                            b.open[b.depth - 1]);
                                    if (fn3 &&
                                        b.open_ns[b.depth - 1] ==
                                            H_NS_HTML &&
                                        h_is_formatting(fn3))
                                        b.depth--;
                                    else
                                        break;
                                }
                                h_afe_clear_to_marker(&b);
                            }
                                /* #659 "after frameset"
                                 * (13.2.6.4.19): </frameset>
                                 * closing the body-level frameset
                                 * switches the phase (tests6:8-12). */
                                if (b.whatwg && b.frameset &&
                                    strcmp(lname, "frameset") == 0)
                                    b.after_frameset = 1;
                                popped = 1;
                                break;
                            }
                        }
                        if (popped) {
                            p = q;
                            text = p;
                            continue;
                        }
                        /* No heading in scope: html5lib still checks
                         * the current node, which is never the token
                         * (tests19:23: </h3> after <p>). */
                        h_diag(&b, "end-tag-too-early",
                               (size_t)(p - b.input_base),
                               "</%s> with no open heading", lname);
                    }
                    /* InHead/AfterHead endTagOther: a </p> before
                     * body content is dropped with unexpected-end-tag
                     * and inserts nothing (tests19:3). */
                    if (b.whatwg && strcmp(lname, "p") == 0 &&
                        !b.body_seen && (b.head_tag_seen ||
                                         b.head_end_seen) &&
                        !b.frameset && !b.after_body && !b.after_html)
                        h_diag(&b, "unexpected-end-tag",
                               (size_t)(p - b.input_base),
                               "</p> outside the body phase");
                    /* #659 13.2.6.4.17: </p> with no p in button
                     * scope inserts an EMPTY <p> and closes it
                     * (tests1:29) — the stray tag still leaves a
                     * node. */
                    if (b.whatwg && b.body_seen &&
                        strcmp(lname, "p") == 0) {
                        int p_open = 0;
                        for (size_t d2 = b.depth; d2 > 0; d2--) {
                            uint8_t oid2 = b.open_id[d2 - 1];
                            if (oid2 == h_id_p) {
                                p_open = 1;
                                break;
                            }
                            if (oid2 == h_id_button ||
                                oid2 == h_id_applet ||
                                oid2 == h_id_caption ||
                                oid2 == h_id_table ||
                                oid2 == h_id_td ||
                                oid2 == h_id_th ||
                                oid2 == h_id_marquee ||
                                oid2 == h_id_object ||
                                oid2 == h_id_select ||
                                oid2 == h_id_template ||
                                h_is_int_point(&b, d2 - 1))
                                break;
                        }
                        if (!p_open) {
                            /* InBody endTagP: no p in button scope
                             * is a parse error even though the
                             * empty p is still inserted
                             * (tests2:60). */
                            h_diag(&b, "unexpected-end-tag",
                                   (size_t)(p - b.input_base),
                                   "</p> with no p in scope");
                            LeptrisElement pe =
                                h_open_element(&b, "p");
                            (void)pe;
                            if (b.depth > 0) b.depth--;
                            p = q;
                            text = p;
                            continue;
                        }
                    }
                    /* #659 adoption agency (WHATWG 13.2.6.4.7):
                     * formatting end tags run the agency — it
                     * consumes the tag when a formatting entry
                     * matched; otherwise the generic path below
                     * is the any-other-end-tag run. */
                    if (b.whatwg && h_in_select(&b) &&
                        h_is_formatting(lname)) {
                        /* A formatting element opened before an open
                         * select is not adopted across the select
                         * boundary (webkit02:49). */
                        size_t sel_idx = 0, fmt_idx = 0;
                        int have_sel = 0, have_fmt = 0;
                        for (size_t d2 = 0; d2 < b.depth; d2++) {
                            const char* on = leptris_element_name(
                                b.open[d2]);
                            if (!on) continue;
                            if (strcmp(on, "select") == 0) {
                                sel_idx = d2;
                                have_sel = 1;
                            }
                            if (strcmp(on, lname) == 0) {
                                fmt_idx = d2;
                                have_fmt = 1;
                            }
                        }
                        if (have_sel && have_fmt && sel_idx > fmt_idx) {
                            p = q;
                            text = p;
                            continue;
                        }
                    }
                    if (b.whatwg_adopt && h_is_formatting(lname)) {
                        /* InTable endTagOther for a formatting end tag
                         * runs the InBody adoption agency under table
                         * voodoo: both codes report (tests1:56
                         * </font> inside font>table). Capture the
                         * context before the agency pops/moves nodes. */
                        int tbl_voodoo =
                            b.whatwg && b.depth > 0 &&
                            h_id_table_ctx(b.open_id[b.depth - 1]);
                        if (h_afe_end(&b, lname,
                                      (size_t)(p - b.input_base))) {
                            if (tbl_voodoo) {
                                h_diag(&b,
                                       "unexpected-end-tag-implies-table-voodoo",
                                       (size_t)(p - b.input_base),
                                       "formatting end tag inside a table");
                                h_diag(&b, "unexpected-end-tag",
                                       (size_t)(p - b.input_base),
                                       "formatting end tag inside a table");
                            }
                            p = q;
                            text = p;
                            continue;
                        }
                    }
                    /* Customizable select (WPT webkit02): end tags
                     * inside <select> process normally (div/button/
                     * datalist/foreign/formatting closes); only
                     * </table> closes the select first and
                     * reprocesses in table context. */
                    if (b.whatwg && h_in_select(&b) &&
                        strcmp(lname, "table") == 0) {
                        for (size_t d2 = b.depth; d2 > 0; d2--)
                            if (strcmp(leptris_element_name(
                                           b.open[d2 - 1]),
                                       "select") == 0) {
                                b.depth = d2 - 1;
                                break;
                            }
                    }
                    /* #659 </html> closing an explicit html element
                     * starts the after-html phase (the depth-0
                     * branch covers bare </html>). Nothing pops —
                     * the insertion point stays in the open body, so
                     * later text/elements keep flowing into it
                     * (webkit01:24-27; 13.2.6.1's "reprocess in
                     * body"). */
                    if (b.whatwg && strcmp(lname, "html") == 0) {
                        b.after_html = 1;
                        b.after_body = 1;
                        b.after_body_done = 0;
                        /* #729: do not clobber the </head> marker — a
                         * document with an explicit </head> keeps its
                         * head-end tail so after-head whitespace is
                         * routed at the html level. */
                        if (!b.head_end_seen)
                            b.head_end_tail = h_split_chain_tail(&b);
                        b.head_end_seen = 1;
                        p = q;
                        text = p;
                        continue;
                    }
                    /* #659 after body (tests19:21): </body> with no
                     * open body starts the after-body phase — later
                     * comments/PIs become html children after the
                     * body; text and elements reprocess into the
                     * body (nothing is popped). */
                    if (b.whatwg && strcmp(lname, "body") == 0) {
                        int body_open = 0;
                        for (size_t d2 = b.depth; d2 > 0; d2--) {
                            const char* on2 =
                                leptris_element_name(b.open[d2 - 1]);
                            if (on2 && strcmp(on2, "body") == 0) {
                                body_open = 1;
                                break;
                            }
                        }
                        if (!body_open) {
                            b.after_body = 1;
                            /* The document's html exists now - a
                             * later <html> merges attrs
                             * (tests2:53). */
                            b.html_seen = 1;
                            /* </body> with no structural <body>:
                             * after-body head-family content
                             * reprocesses INTO the body, so the
                             * lift window closes here (tests15:4). */
                            if (!b.lift_closed) {
                                b.lift_closed = 1;
                                b.lift_boundary = h_split_chain_tail(&b);
                            }
                            p = q;
                            text = p;
                            continue;
                        }
                        /* Body IS open: 13.2.6.1's </body> rule
                         * switches the phase WITHOUT popping — the
                         * stack keeps [html, body], so reprocessed
                         * content lands inside the body. */
                        b.after_body = 1;
                        b.after_body_done = 0;
                        p = q;
                        text = p;
                        continue;
                    } else if (b.whatwg && strcmp(lname, "head") == 0) {
                        int head_found2 = 0;
                        for (size_t d2 = b.depth; d2 > 0; d2--)
                            if (b.open_id[d2 - 1] == h_id_head) {
                                b.head_end_seen = 1;
                                b.head_end_tail = h_split_chain_tail(&b);
                                head_found2 = 1;
                                break;
                            }
                        /* 13.2.6.4.1 "before head": a stray </head>
                         * acts as anything-else - an EMPTY head
                         * is created and immediately closed
                         * (tests6:1: the ws after it is
                         * after-head, not before-head). */
                        if (!head_found2 && !b.head_tag_seen &&
                            !b.body_seen && !b.frameset) {
                            if (text < p) {
                                LeptrisTextNode* t =
                                    h_text_node(&b, text, p);
                                if (t)
                                    h_append(&b,
                                             (LeptrisNodeRef)t);
                            }
                            b.head_tag_seen = 1;
                            b.head_end_seen = 1;
                            b.head_end_tail = h_split_chain_tail(&b);
                            p = q;
                            text = p;
                            continue;
                        }
                        /* #729: the structural <head> tag was dropped
                         * (no head element on the stack) — this
                         * </head> still ends the head phase. The
                         * generic end-tag flush above already
                         * appended the pending in-head text, so the
                         * marker names the head's last node. */
                        if (!head_found2 && b.head_tag_seen &&
                            !b.head_end_seen) {
                            b.head_end_seen = 1;
                            b.head_end_tail = h_split_chain_tail(&b);
                            p = q;
                            text = p;
                            continue;
                        }
                    }
                    /* 13.2.6.5 "in foreign content" end: a
                     * TABLE-STRUCTURAL end tag pops the foreign
                     * scope first and reprocesses under the HTML
                     * table rules - the token reaches the HTML
                     * element of the same name below the foreign
                     * subtree (namespace-sensitivity:1: </td>
                     * behind an svg <td> closes the HTML cell;
                     * the trailing text then fosters from the
                     * row). */
                    if (b.whatwg && b.depth > 0 &&
                        (strcmp(lname, "td") == 0 ||
                         strcmp(lname, "th") == 0 ||
                         strcmp(lname, "tr") == 0 ||
                         strcmp(lname, "tbody") == 0 ||
                         strcmp(lname, "thead") == 0 ||
                         strcmp(lname, "tfoot") == 0 ||
                         strcmp(lname, "caption") == 0 ||
                         strcmp(lname, "colgroup") == 0 ||
                         strcmp(lname, "table") == 0)) {
                        for (size_t d2 = b.depth; d2 > 0; d2--) {
                            const char* on2 =
                                leptris_element_name(b.open[d2 - 1]);
                            if (!on2) break;
                            if (b.open_ns[d2 - 1] == H_NS_HTML) {
                                if (strcmp(on2, lname) == 0 &&
                                    d2 < b.depth) {
                                    b.depth = d2;   /* burst the
                                                    * foreign scope */
                                    break;
                                }
                                /* A SPECIAL HTML element that is
                                 * not the target ends the burst -
                                 * the token is out of scope. An
                                 * ordinary one (span) is just
                                 * formatting-ish content - walk
                                 * past it. */
                                if (h_is_special_ww(on2)) break;
                            }
                        }
                    }
                    /* 13.2.6.1: </body> switches to "after body"
                     * regardless of the stack shape - with a
                     * synthesized body there is no body element on
                     * the stack to match, and the phase flag must
                     * still flip (tests19:21, tests1:34). */
                    if (b.whatwg && !b.after_body && nlen == 4 &&
                        h_lower(ns[0]) == 'b' &&
                        h_lower(ns[1]) == 'o' &&
                        h_lower(ns[2]) == 'd' &&
                        h_lower(ns[3]) == 'y') {
                        int body_open2 = 0;
                        for (size_t d3 = 0; d3 < b.depth; d3++)
                            if (b.open_ns[d3] == H_NS_HTML &&
                                b.open_id[d3] == h_id_body)
                                body_open2 = 1;
                        if (!body_open2) {
                            b.after_body = 1;
                            b.after_body_done = 0;
                        }
                    }
                    for (size_t d = b.depth; d > 0; d--) {
                        const char* on = leptris_element_name(b.open[d - 1]);
                        /* #659: foreign slots store the
                         * case-ADJUSTED name (foreignObject) —
                         * match the raw source case-insensitively;
                         * HTML slots stay exact lowercase. */
                        int tag_match = 0;
                        if (on) {
                            if (b.whatwg &&
                                strcmp(lname, "template") == 0) {
                                /* </template> follows the in-head rules: only an
                                 * HTML-namespace template matches - an SVG
                                 * template element is foreign content
                                 * (template.dat:100). */
                                tag_match =
                                    b.open_ns[d - 1] == H_NS_HTML &&
                                    strcmp(on, "template") == 0;
                            } else if (b.open_ns[d - 1] != H_NS_HTML) {
                                size_t ol = strlen(on);
                                tag_match = ol == nlen;
                                for (size_t i = 0;
                                     tag_match && i < nlen; i++)
                                    if (h_lower(ns[i]) !=
                                        h_lower(on[i]))
                                        tag_match = 0;
                            } else {
                                tag_match = strcmp(on, lname) == 0;
                            }
                        }
                        /* #659 in-body any-other-end-tag: crossing
                         * a fencing element that is not the target
                         * ignores the token. FORMATTING targets (the
                         * AAA fallback - the entry sat behind a scope
                         * marker or is absent) fence at any special
                         * element except address/div/p; other targets
                         * fence only at the classic scope set (the
                         * corpus keeps list/block closes working
                         * through them - tests1:25/34). */
                        if (b.whatwg && on &&
                            b.open_ns[d - 1] == H_NS_HTML &&
                            !tag_match &&
                            strcmp(lname, "template") != 0 &&
                            !h_is_heading(lname)) {
                            int fenced;
                            if (h_is_formatting(lname)) {
                                fenced = h_is_special_ww(on) &&
                                         strcmp(on, "address") != 0 &&
                                         strcmp(on, "div") != 0 &&
                                         strcmp(on, "p") != 0;
                            } else if (!h_is_special_ww(lname)) {
                                /* 13.2.6.4.7 "any other end tag":
                                 * an ORDINARY target (not special,
                                 * not formatting - cite, span,
                                 * custom names) fences at EVERY
                                 * special element; address/div/p
                                 * carve-outs do NOT apply
                                 * (tests1:60: </cite> ignores at
                                 * the <div>). */
                                fenced = h_is_special_ww(on);
                            } else {
                                /* </address> closes through the
                                 * fence (tests20:41); everything
                                 * else fences - div still stops
                                 * at marquee (tests1:26). List
                                 * items additionally fence at
                                 * ul/ol - the LIST scope
                                 * (tests1:104: </li> inside an
                                 * open <ul> is ignored). */
                                fenced = ((h_ieq_raw(on, "button") ||
                                           h_ieq_raw(on, "marquee") ||
                                           h_ieq_raw(on, "object") ||
                                           h_ieq_raw(on, "applet")) &&
                                          strcmp(lname, "address") !=
                                              0) ||
                                          ((strcmp(lname, "li") ==
                                                0 ||
                                            strcmp(lname, "dd") == 0 ||
                                            strcmp(lname, "dt") == 0) &&
                                           (h_ieq_raw(on, "ul") ||
                                            h_ieq_raw(on, "ol"))) ||
                                          /* html5lib endTagOther: a
                                           * raw-text name has no
                                           * in-body handler, so the
                                           * walk errors at the first
                                           * special node. */
                                          (h_is_rawtext_name(lname) &&
                                           h_is_special_ww(on));
                            }
                            if (fenced && strcmp(lname, "table") != 0) {
                                /* #1771: html5lib's walk reports
                                 * unexpected-end-tag when a special
                                 * element stops the search before
                                 * the target is found (endTagOther);
                                 * the list-scope fences map to its
                                 * endTagListItem not-in-scope
                                 * error. */
                                h_diag(&b, "unexpected-end-tag",
                                       (size_t)(p - b.input_base),
                                       "</%s> ignored: a special "
                                       "element fences the target",
                                       lname);
                                break;
                            }
                        }
                        if (on && tag_match) {
                            /* Scope guard (WHATWG): a foreign
                             * integration point between the
                             * current node and the match puts the
                             * target OUT OF SCOPE — the tag is
                             * ignored (13.2.4.2 boundary list). */
                            int fenced = 0;
                            if (b.whatwg &&
                                strcmp(lname, "template") != 0 &&
                                b.open_ns[d - 1] == H_NS_HTML) {
                                /* A foreign match (svg/math names)
                                 * is the foreign-content close -
                                 * an integration point above it is
                                 * not a scope break
                                 * (webkit02:21: </svg> behind an
                                 * svg <title> still closes the
                                 * svg). */
                                for (size_t k = b.depth; k > d; k--)
                                    if (h_is_int_point(&b, k - 1)) {
                                        fenced = 1;
                                        break;
                                    }
                            }
                            if (fenced) break;
                            /* #659 "in template" fence: a
                             * non-template end tag whose nearest
                             * match is the template itself or an
                             * ancestor of it is ignored — nothing
                             * pops past the nearest template. */
                            if (b.whatwg) {
                                int ti = h_template_idx(&b);
                                if (ti >= 0 &&
                                    strcmp(lname, "template") != 0 &&
                                    (int)(d - 1) <= ti)
                                    break;
                            }
                            /* html5lib endTagBlock / endTagListItem /
                             * endTagAppletMarqueeObject: after the
                             * implied-end pass, a non-implied element
                             * above the target makes the close too
                             * early (tests3:11: </pre> over <div>). */
                            if (b.whatwg && b.open_ns[d - 1] == H_NS_HTML &&
                                h_is_tooearly_target(lname)) {
                                for (size_t k = d; k < b.depth; k++) {
                                    const char* an2 =
                                        leptris_element_name(b.open[k]);
                                    if (an2 &&
                                        b.open_ns[k] == H_NS_HTML &&
                                        !h_is_implied_end_name(an2)) {
                                        h_diag(&b, "end-tag-too-early",
                                               (size_t)(p - b.input_base),
                                               "</%s> closes over <%s>",
                                               lname, an2);
                                        break;
                                    }
                                }
                            }
                            h_pop_to(&b, d - 1);
                            /* Old-suite </table> rule: closes
                             * formatting BELOW the table - only
                             * entries the agency can still SEE
                             * (marker-scoped); consumed ones stay
                             * OPEN and own trailing TEXT content
                             * (tests1:21). */
                            if (b.whatwg &&
                                strcmp(lname, "table") == 0) {
                                while (b.depth > 0) {
                                    const char* fn3 =
                                        leptris_element_name(
                                            b.open[b.depth - 1]);
                                    if (fn3 &&
                                        b.open_ns[b.depth - 1] ==
                                            H_NS_HTML &&
                                        h_is_formatting(fn3) &&
                                        h_afe_find(&b, fn3) >= 0)
                                        b.depth--;
                                    else
                                        break;
                                }
                                {
                                    int mk2 = 0;
                                    for (int mi2 = 0;
                                         mi2 < b.afe_n; mi2++)
                                        if (b.afe_marker[mi2])
                                            mk2++;
                                    /* A table marker that fences
                                     * NOTHING (no formatting opened
                                     * inside that table) is dead -
                                     * drop it so later text can
                                     * reconstruct the entries behind
                                     * it (tricky01:8's nested
                                     * <TABLE><tr></tr></TABLE>). */
                                    if (b.afe_n > 0 &&
                                        b.afe_marker[b.afe_n - 1] &&
                                        b.afe_mkind[b.afe_n - 1] == 1)
                                        h_afe_remove_idx(&b,
                                                         b.afe_n - 1);
                                    /* Only with a still-open cell
                                     * (table+cell markers) - with
                                     * cells closed the fostered
                                     * entries must reconstruct for
                                     * the following TEXT (78). */
                                    if (mk2 >= 2)
                                        b.post_table_text = 1;
                                }
                            }
                            /* #659 "after frameset" phase switch —
                             * second match path (template-aware). */
                            if (b.whatwg && b.frameset &&
                                strcmp(lname, "frameset") == 0)
                                b.after_frameset = 1;
                            /* #659 content-level closes restore the
                             * template's saved mode (the reset-
                             * appropriately template clause):
                             * row -> in-table-body, cell -> in-row,
                             * section/caption/colgroup -> in-table. */
                            if (b.whatwg && b.depth > 0) {
                                const char* pt = leptris_element_name(
                                    b.open[b.depth - 1]);
                                if (pt &&
                                    strcmp(pt, "template") == 0) {
                                    unsigned char* tm =
                                        &b.tmpl_mode[b.depth - 1];
                                    if (strcmp(lname, "tr") == 0)
                                        *tm = H_TPLM_IN_TBODY;
                                    else if (strcmp(lname, "td") == 0 ||
                                             strcmp(lname, "th") == 0)
                                        *tm = H_TPLM_IN_ROW;
                                    else if (strcmp(lname, "tbody") == 0 ||
                                             strcmp(lname, "thead") == 0 ||
                                             strcmp(lname, "tfoot") == 0 ||
                                             strcmp(lname, "caption") == 0 ||
                                             strcmp(lname, "colgroup") == 0)
                                        *tm = H_TPLM_IN_TABLE;
                                }
                            }
                            /* Marker-scope closes clear the active
                             * formatting list up to their marker
                             * (13.2.4.3 cell/applet close). */
                            if (b.whatwg_adopt &&
                                (strcmp(on, "applet") == 0 ||
                                 strcmp(on, "marquee") == 0 ||
                                 strcmp(on, "object") == 0 ||
                                 strcmp(on, "td") == 0 ||
                                 strcmp(on, "th") == 0 ||
                                 strcmp(on, "caption") == 0 ||
                                 strcmp(on, "template") == 0))
                                h_afe_clear_to_marker(&b);
                            break;
                        }
                    }
                }
            } else if (b.whatwg && nlen == 4 &&
                       (h_lower(ns[0]) == 'h' || h_lower(ns[0]) == 'b')) {
                /* #659 structural end tags with nothing open:
                 * </head> ends the head phase (tests19:3), </body>
                 * starts the after-body phase (tests19:21), and
                 * </html> ends the head phase too — content after
                 * it belongs to the body (tests1:93). Any of them
                 * also ends the INITIAL mode, so trailing head
                 * whitespace survives as an html child instead of
                 * being eaten by the leading-whitespace drop
                 * (webkit01:35/36). */
                b.left_initial = 1;
                if (h_lower(ns[0]) == 'h' && h_lower(ns[1]) == 'e' &&
                    h_lower(ns[2]) == 'a' && h_lower(ns[3]) == 'd') {
                    b.head_end_seen = 1;
                    b.head_end_tail = h_split_chain_tail(&b);
                } else if (h_lower(ns[0]) == 'h' &&
                           h_lower(ns[1]) == 't' &&
                           h_lower(ns[2]) == 'm' &&
                           h_lower(ns[3]) == 'l') {
                    b.head_end_seen = 1;
                    b.head_end_tail = h_split_chain_tail(&b);
                    b.after_html = 1;
                } else if (h_lower(ns[0]) == 'b' &&
                           h_lower(ns[1]) == 'o' &&
                           h_lower(ns[2]) == 'd' &&
                           h_lower(ns[3]) == 'y') {
                    b.after_body = 1;
                    /* The document's html exists now - a later
                     * <html> merges attrs (tests2:53). */
                    b.html_seen = 1;
                }
            }
            p = q;
            text = p;
            continue;
        }

        if (k1 == '?') {
            /* Processing instructions (WPT processing-instructions.dat):
             * `<?target data>` / `<?target?>` is a PI node for a valid
             * target (ASCII NameStart `[A-Za-z_]`, then `[A-Za-z0-9_-]`,
             * not starting with "xml" case-insensitively) followed by
             * whitespace, `?` or `>`. Other `<?` constructs stay bogus
             * comments; an unterminated PI at EOF is dropped. The html4
             * entry keeps libxml2's PI shape. */
            if (text < p) {
                size_t dlen = 0;
                LeptrisTextNode* t = h_text_node(&b, text, p);
                if (t) {
                    h_reconstruct(&b);
                    h_append(&b, (LeptrisNodeRef)t);
                }
            }
            const char* ts = p + 2;   /* skip "<?" */
            if (b.whatwg) {
                if (ts >= end) { p = end; text = p; continue; }
                const char* q = ts;
                while (q < end) {
                    unsigned char uc = (unsigned char)*q;
                    if ((uc >= 'A' && uc <= 'Z') ||
                        (uc >= 'a' && uc <= 'z') ||
                        (uc >= '0' && uc <= '9') || uc == '_' ||
                        uc == '-')
                        q++;
                    else
                        break;
                }
                int next_ok = q >= end || *q == '>' || *q == '?' ||
                              h_is_ws(*q);
                if (h_pi_valid_target(ts, (size_t)(q - ts)) && next_ok) {
                    const char* gt = q;
                    while (gt < end && *gt != '>') gt++;
                    if (gt >= end) {
                        /* Unterminated processing instruction at EOF. */
                        p = end;
                        text = p;
                        continue;
                    }
                    const char* ds = q;
                    while (ds < gt && h_is_ws(*ds)) ds++;
                    const char* de = gt;
                    if (de > ds && de[-1] == '?') de--;
                    size_t tlen2 = (size_t)(q - ts);
                    size_t dlen2 = (size_t)(de - ds);
                    char* tgt = (char*)leptris_pool_alloc(
                        b.pool, tlen2 + 1);
                    char* dat2 = (char*)leptris_pool_alloc(
                        b.pool, dlen2 + 1);
                    if (tgt && dat2) {
                        memcpy(tgt, ts, tlen2);
                        tgt[tlen2] = 0;
                        if (dlen2) memcpy(dat2, ds, dlen2);
                        dat2[dlen2] = 0;
                        LeptrisNodeRef pi =
                            leptris_pi_node_create(doc, tgt, dat2);
                        if (pi) h_place_misc_node(&b, pi);
                    }
                    p = gt + 1;
                    text = p;
                    continue;
                }
                const char* q2 = ts;
                while (q2 < end && *q2 != '>') q2++;
                char* dat = (char*)leptris_pool_alloc(
                    b.pool, 1 + (size_t)(q2 - ts) + 1);
                if (dat) {
                    dat[0] = '?';
                    memcpy(dat + 1, ts, (size_t)(q2 - ts));
                    dat[1 + (q2 - ts)] = 0;
                    h_bogus_comment(&b, dat,
                                    1 + (size_t)(q2 - ts));
                }
                p = (q2 < end) ? q2 + 1 : end;
                text = p;
                continue;
            }
            const char* q = ts;
            while (q < end && !h_is_ws(*q) && *q != '>') q++;
            size_t tlen = (size_t)(q - ts);
            const char* de = (q < end && *q == '>') ? q : q;
            while (de < end && *de != '>') de++;
            const char* ds = ts + tlen;
            while (ds < de && h_is_ws(*ds)) ds++;   /* libxml2 trims */
            size_t dlen = (size_t)(de > ds ? de - ds : 0);
            char* tgt = (char*)leptris_pool_alloc(b.pool, tlen + 1);
            char* dat = (char*)leptris_pool_alloc(b.pool, dlen + 1);
            /* libxml2 HTML parity (#1748): the XML-declaration
             * construct ('<?xml ...?>') is an XML-ism — the HTML
             * lane skips it entirely. Retaining it as a PI made the
             * data carry the terminator '?' (serialized
             * '<?xml ...??>'), and the declaration metadata + PI
             * doubled when the serializer's xml_declaration rode
             * along. */
            if (tlen == 3 && (ts[0] | 0x20) == 'x' &&
                (ts[1] | 0x20) == 'm' && (ts[2] | 0x20) == 'l') {
                p = (de < end) ? de + 1 : end;
                text = p;
                continue;
            }
            if (tgt && dat) {
                memcpy(tgt, ts, tlen);
                tgt[tlen] = 0;
                if (dlen) memcpy(dat, ds, dlen);
                dat[dlen] = 0;
                LeptrisNodeRef pi = leptris_pi_node_create(doc, tgt, dat);
                if (pi) h_append(&b, pi);
            }
            p = (de < end) ? de + 1 : end;
            text = p;
            continue;
        }

        if (!h_isalnum(k1) && k1 != '_' && k1 != ':') {
            /* '<' not starting a tag: literal text. */
            p++;
            continue;
        }

        /* Start tag. Even a dropped structural tag ends the
         * initial insertion mode — later comments are in-flow. */
        /* "before html" whitespace-only text before the first tag
         * is ignored (13.2.6.2.1, tests2:50) — drop the pending
         * run before the mode flips. */
        if (b.whatwg && !b.left_initial && text < p) {
            int ws_only = 1;
            for (const char* c = text; c < p; c++)
                if (*c != 0 && !h_is_ws(*c)) { ws_only = 0; break; }
            if (ws_only) text = p;
        }
        /* #1771: a start tag in the doctype-less initial insertion
         * mode is expected-doctype-but-got-start-tag (13.2.6.4.1) —
         * even when the tag itself is a dropped structural one. */
        if (b.whatwg && !b.left_initial && !doc->doctype)
            h_diag(&b, "expected-doctype-but-got-start-tag",
                   (size_t)(p - b.input_base),
                   "start tag in the initial insertion mode");
        b.left_initial = 1;
        /* 13.2.5.4.4: non-whitespace body text (NUL ignored — an
         * ignored token cannot clear the flag) clears frameset-ok;
         * the pending run [text, p) is body text here. */
        if (b.whatwg && b.frameset_ok && h_template_idx(&b) < 0 && text < p) {
            for (const char* c = text; c < p; c++)
                if (*c != 0 && !h_is_ws(*c)) { b.frameset_ok = 0; break; }
        }

        /* #659 eof-in-tag (13.2.5.44): an unterminated tag at EOF is
         * a parse error — the tag is dropped, pending text lands,
         * parsing ends (webkit01:4: '<di' -> empty body). */
        if (b.whatwg && !memchr(p, '>', (size_t)(end - p))) {
            /* #1771: eof-in-tag (13.2.5.44). */
            h_diag(&b, "eof-in-tag", (size_t)(p - b.input_base),
                   "start tag at EOF is dropped");
            if (text < p) {
                LeptrisTextNode* t = h_text_node(&b, text, p);
                if (t) h_append(&b, (LeptrisNodeRef)t);
            }
            p = end;
            text = p;
            continue;
        }

        const char* ns = p + 1;
        /* EOF inside a start tag (an unterminated quoted
         * attribute) never emits the token - the tag is DROPPED
         * (webkit02:5). Quote-aware: a '>' inside quotes does
         * not close. */
        if (b.whatwg) {
            const char* scan = ns;
            char quote = 0;
            int closed = 0;
            int after_eq = 0;
            while (scan < end) {
                if (quote) {
                    if (*scan == quote) quote = 0;
                } else if (*scan == '=') {
                    after_eq = 1;
                } else if (h_is_ws(*scan)) {
                    /* ws keeps the eq state per attr grammar */
                } else if (after_eq &&
                           (*scan == '"' || *scan == '\'')) {
                    quote = *scan;
                    after_eq = 0;
                } else {
                    after_eq = 0;
                    if (*scan == '>') {
                        closed = 1;
                        break;
                    }
                }
                scan++;
            }
            if (!closed) {
                /* #1771: eof-in-tag — the unterminated START tag
                 * is dropped (13.2.5.44, webkit02:5). */
                h_diag(&b, "eof-in-tag", (size_t)(p - b.input_base),
                       "start tag at EOF is dropped");
                if (text < p) {
                    LeptrisTextNode* t =
                        h_text_node(&b, text, p);
                    if (t) h_append(&b, (LeptrisNodeRef)t);
                }
                p = end;
                text = p;
                continue;
            }
        }
        const char* q = ns;
        while (q < end && !h_is_ws(*q) && *q != '>' && *q != '/') q++;
        size_t nlen = (size_t)(q - ns);
        char* name = h_pooled_lower(b.pool, ns, nlen);
        if (name && b.whatwg && strcmp(name, "html") != 0) {
            if (b.after_html &&
                !(b.frameset && strcmp(name, "noframes") == 0)) {
                /* AfterAfterBody / AfterAfterFrameset startTagOther
                 * (only html — and noframes in the frameset flavor —
                 * is accepted). */
                h_diag(&b, "expected-eof-but-got-start-tag",
                       (size_t)(p - b.input_base),
                       "<%s> after </html>", name);
            } else if (b.after_body && !b.after_body_done &&
                       !b.frameset && !b.after_body_diag_done) {
                /* AfterBody startTagOther: the first non-html start
                 * tag after </body> errors and moves the phase back
                 * to in-body (tests15:4/6, tests9:21, tests10:20).
                 * Bookkeeping is diagnostic-only: after_body_done
                 * also gates comment placement. */
                h_diag(&b, "unexpected-start-tag-after-body",
                       (size_t)(p - b.input_base),
                       "<%s> after </body>", name);
                b.after_body_diag_done = 1;
            }
            /* AfterHead startTagFromHead: a head-only start tag in
             * the window after </head> and before body content is
             * processed in head but reported out-of-my-head
             * (tests7:3/4). */
            if (b.head_end_seen && !b.body_seen && !b.body_tag_seen &&
                !b.frameset && !b.after_body &&
                (strcmp(name, "base") == 0 ||
                 strcmp(name, "basefont") == 0 ||
                 strcmp(name, "bgsound") == 0 ||
                 strcmp(name, "link") == 0 ||
                 strcmp(name, "meta") == 0 ||
                 strcmp(name, "noframes") == 0 ||
                 strcmp(name, "script") == 0 ||
                 strcmp(name, "style") == 0 ||
                 strcmp(name, "title") == 0)) {
                h_diag(&b, "unexpected-start-tag-out-of-my-head",
                       (size_t)(p - b.input_base),
                       "<%s> after </head>", name);
            }
        }
        if (!name) goto done;
        /* #659 (13.2.6.4.7): <image> is renamed <img> and
         * reprocessed (tests1:90); html5lib reports the legacy
         * spelling as image-start-tag (tests19:89). */
        if (b.whatwg && strcmp(name, "image") == 0) {
            h_diag(&b, "image-start-tag",
                   (size_t)(p - b.input_base),
                   "<image> acts as <img>");
            name = h_pooled_lower(b.pool, "img", 3);
        }
        /* #1218: ONE classification per start tag — every
         * downstream consumer (frameset-ok, void, open) reads the
         * resolved entry instead of re-walking the bucket. */
        const HTagInfo* tinfo = h_tag_lookup(name);
        uint8_t tid = tinfo ? (uint8_t)(tinfo - h_tag_infos)
                            : (uint8_t)H_ID_UNKNOWN;
        /* 13.2.5.4.4: the enumerated start tags clear frameset-ok;
         * <input type=hidden> does not (webkit01:51). */
        b.input_hidden_tag =
            b.whatwg && nlen == 5 && strcmp(name, "input") == 0 &&
            h_input_type_hidden(q, end);
        if (b.whatwg && b.frameset_ok && tinfo &&
            (tinfo->fo_void & 2) &&
            !(nlen == 5 && strcmp(name, "input") == 0 &&
              h_input_type_hidden(q, end))) {
            b.frameset_ok = 0;
        }
        /* A <template> processed as body content clears frameset-ok
         * (template.dat:47/661: <p><template></template><frameset>
         * keeps the body); a template in the head phase does not
         * (template.dat:45). */
        if (b.whatwg && strcmp(name, "template") == 0 && b.body_seen)
            b.frameset_ok = 0;
        /* #659 in-body proxy: anything that is not head-only
         * content or a structural tag means body content. */
        if (b.whatwg && !b.body_seen) {
            static const char* const k_head_only[] = {
                "base", "basefont", "bgsound", "link", "meta",
                "noscript", "script", "style", "template", "title",
                "noframes", "html", "head", "body", "frameset",
                NULL};
            int head_only = 0;
            for (int i = 0; k_head_only[i]; i++)
                if (strcmp(name, k_head_only[i]) == 0) {
                    head_only = 1;
                    break;
                }
            if (!head_only) {
                /* 13.2.6.4.1: whitespace still in the "before
                 * head" phase (no head yet, the html element -
                 * explicit or implied - has no children) drops
                 * when the first body-content token arrives
                 * (tricky01:4: <html>\n<dl> keeps dl the first
                 * body child). */
                if (text < p && !b.head_tag_seen &&
                    !b.body_tag_seen && !b.frameset) {
                    int ws_only2 = 1;
                    for (const char* c = text; c < p; c++)
                        if (*c != 0 && !h_is_ws(*c)) {
                            ws_only2 = 0;
                            break;
                        }
                    if (ws_only2 &&
                        (b.depth == 0 ||
                         (b.depth == 1 && b.open[0] &&
                          b.open_id[0] == h_id_html &&
                          !leptris_node_first_child(
                              (LeptrisNodeRef)b.open[0]))))
                        text = p;
                }
                b.body_seen = 1;
                /* WHATWG only: implied body content closes the
                 * head-lift window at the last node before it (a
                 * later fostered or after-body title/meta is BODY
                 * content, never head - tests7:2/5, tests15:4/6). */
                if (b.whatwg && !b.lift_closed) {
                    b.lift_closed = 1;
                    b.lift_boundary = h_split_chain_tail(&b);
                }
            }
        }

        /* Structural tags at top level (no explicit <html> open):
         * WHATWG's implicit head/body phases — the commit-time
         * synthesis provides the real elements, so the bare tags
         * themselves disappear. Also DIRECTLY inside an explicit
         * <html> element (tests1:11/13/101: <html><head><body>
         * keeps the body out of the head). Their ATTRIBUTES are
         * stashed and land on the synthesized elements. */
        int structural_ctx =
            b.depth == 0 ||
            (b.whatwg && b.depth == 1 && b.open[0] &&
             b.open_id[0] == h_id_html);
        if (structural_ctx && !b.frameset &&
            (strcmp(name, "head") == 0 || strcmp(name, "body") == 0)) {
            /* Flush pending text first: the branch continues below,
             * never reaching the generic pre-element flush - the
             * after-</head> whitespace must land on the chain to
             * become an html child (webkit01:35). */
            if (text < p) {
                LeptrisTextNode* t = h_text_node(&b, text, p);
                if (t) h_append(&b, (LeptrisNodeRef)t);
            }
            if (strcmp(name, "body") == 0) {
                /* InBody startTagBody always reports
                 * unexpected-start-tag for a second <body>
                 * (tests2:16); the first one is the phase entry. */
                if (b.whatwg && (b.body_tag_seen || b.body_seen))
                    h_diag(&b, "unexpected-start-tag",
                           (size_t)(p - b.input_base),
                           "<body> after the body exists");
                b.body_tag_seen = 1;
                if (b.whatwg) b.frameset_ok = 0;
                /* Only the FIRST structural <body> marks the
                 * lift boundary — a later one would re-enable the
                 * head lift after body content began (tests1:88:
                 * <body><body> keeps base/link/meta in body). */
                if (!b.lift_closed) {
                    b.lift_closed = 1;
                    b.lift_boundary = h_split_chain_tail(&b);
                }
            } else {
                /* InBody/AfterHead startTagHead: any <head> after
                 * the head phase started is an unexpected start tag
                 * (tests6:1: </head> <head>). */
                /* An explicit <head> while the IMPLIED head already
                 * holds head content is html5lib's InHead
                 * startTagHead — two-heads-are-not-better-than-one
                 * (tests3:13: <html><meta><head>). */
                int head_content_before = 0;
                if (!b.head_tag_seen && !b.head_end_seen &&
                    b.depth == 1 && b.open[0] &&
                    b.open_id[0] == h_id_html) {
                    LeptrisNodeRef hc =
                        leptris_node_last_child_internal(
                            (LeptrisNode*)b.open[0]);
                    if (hc && leptris_node_get_type(hc) ==
                                  LEPTRIS_NODE_TYPE_ELEMENT) {
                        const char* hn2 = leptris_element_name(
                            (LeptrisElement)hc);
                        head_content_before =
                            hn2 && (h_ieq_raw(hn2, "title") ||
                                    h_ieq_raw(hn2, "meta") ||
                                    h_ieq_raw(hn2, "link") ||
                                    h_ieq_raw(hn2, "base") ||
                                    h_ieq_raw(hn2, "basefont") ||
                                    h_ieq_raw(hn2, "bgsound") ||
                                    h_ieq_raw(hn2, "script") ||
                                    h_ieq_raw(hn2, "style") ||
                                    h_ieq_raw(hn2, "noframes") ||
                                    h_ieq_raw(hn2, "noscript") ||
                                    h_ieq_raw(hn2, "template"));
                    }
                }
                if (b.whatwg && head_content_before)
                    h_diag(&b,
                           "two-heads-are-not-better-than-one",
                           (size_t)(p - b.input_base),
                           "<head> in the implied head");
                else if (b.whatwg &&
                    (b.head_tag_seen || b.head_end_seen ||
                     b.body_tag_seen || b.body_seen))
                    h_diag(&b, "unexpected-start-tag",
                           (size_t)(p - b.input_base),
                           "<head> after the head phase");
                /* Before-head ends here: later comments are head
                 * content; earlier ones stay html-prefix children. */
                b.head_tag_seen = 1;
                b.head_tag_tail = h_split_chain_tail(&b);
            }
            if (b.whatwg)
                h_stash_attrs(&b, q, end,
                              strcmp(name, "head") == 0
                                  ? b.head_attrs
                                  : b.body_attrs,
                              strcmp(name, "head") == 0
                                  ? &b.head_attr_n
                                  : &b.body_attr_n);
            while (q < end && *q != '>') q++;
            p = (q < end) ? q + 1 : end;
            text = p;
            continue;
        }

        /* #659 frameset mode (WHATWG): a <frameset> before any
         * body content replaces the body; after content it is
         * ignored. Inside an open frameset it nests. html/head/
         * body tokens in frameset context are dropped. */
        if (b.whatwg && strcmp(name, "frameset") == 0 &&
            !h_top_foreign(&b)) {
            /* frameset is NOT in the 13.2.6.5 breakout list: inside
             * foreign content it is a plain foreign element
             * (plain-text-unsafe:16-23). */
            /* #1771: html5lib's InBody startTagFrameset always
             * reports unexpected-start-tag — the frameset either
             * converts (body element absent, frameset-ok set) or is
             * ignored. frameset_ok==0 marks the InBody phase: any
             * body tag/content (or a frameset-ok-clearing start)
             * has already been seen. AfterHead converters keep
             * frameset_ok==1 and stay clean (webkit01:51). */
            if (!b.frameset_ok && !b.frameset &&
                h_template_idx(&b) < 0)
                h_diag(&b, "unexpected-start-tag",
                       (size_t)(p - b.input_base),
                       "frameset in the body phase");
            /* depth<=1: at most the (explicit or synthesized) html
             * element is open; frameset-ok is the spec gate and the
             * body is removed wholesale when it converts. */
            if (!b.frameset && b.frameset_ok &&
                h_template_idx(&b) < 0) {
                /* 13.2.6.4.10: inside a template the frameset is
                 * IGNORED - the template's "in body" has no body
                 * to replace (template.dat:42). */
                /* 13.2.6.4.9: the conversion removes the body
                 * element and everything open above it — the new
                 * frameset opens at html level, not inside the
                 * current insertion point (plain-text-unsafe:23:
                 * <svg><p><frameset> converts; p's subtree drops
                 * with the body). */
                b.frameset = 1;
                /* Keep an EXPLICIT <html> on the stack — the
                 * finisher's explicit-html path keys off it
                 * (plain-text-unsafe:2/3 regressed without). */
                b.depth =
                    (b.depth > 0 && b.open[0] &&
                     b.open_id[0] == h_id_html)
                        ? 1 : 0;
                /* falls through: the normal open pushes it */
            } else if (!(b.frameset && b.depth > 0)) {
                /* Dropped token: flush pending text first. */
                if (text < p) {
                    LeptrisTextNode* t =
                        h_text_node(&b, text, p);
                    if (t) h_append(&b, (LeptrisNodeRef)t);
                }
                while (q < end && *q != '>') q++;
                p = (q < end) ? q + 1 : end;
                text = p;
                continue;
            }
        } else if (b.whatwg && b.frameset &&
                   (strcmp(name, "head") == 0 ||
                    strcmp(name, "body") == 0 ||
                    (!b.html_seen && strcmp(name, "html") == 0))) {
            /* html drops WITHOUT the merge gate only when none was
             * seen; a second <html> merges attrs (tests19:38) via
             * the html_seen branch below. */
            while (q < end && *q != '>') q++;
            p = (q < end) ? q + 1 : end;
            text = p;
            continue;
        } else if (b.whatwg && h_template_idx(&b) >= 0 &&
                   (strcmp(name, "html") == 0 ||
                    strcmp(name, "head") == 0 ||
                    strcmp(name, "body") == 0)) {
            /* #659 "in template": structural tags drop entirely
             * (html5lib template.dat:64-67 — attrs do NOT merge
             * onto the outer elements). */
            if (text < p) {
                LeptrisTextNode* t = h_text_node(&b, text, p);
                if (t) h_append(&b, (LeptrisNodeRef)t);
            }
            while (q < end && *q != '>') q++;
            p = (q < end) ? q + 1 : end;
            text = p;
            continue;
        }

        /* #659 "in frameset" (WHATWG 13.2.6.4.18): inside
         * frameset content only frameset/frame/noframes is live;
         * other start tags drop, non-whitespace text drops. Also
         * after </html> (after-html reprocesses into the frameset
         * body, tests19:42). */
        if (b.whatwg && b.frameset &&
            (b.depth > 0 || b.after_html || b.after_frameset) &&
            strcmp(name, "frameset") != 0 &&
            strcmp(name, "frame") != 0 &&
            strcmp(name, "noframes") != 0 &&
            strcmp(name, "html") != 0) {
            /* html5lib phase verdicts for the dropped token (the
             * after-</html> flavor is emitted at the start-tag
             * dispatch): AfterFrameset names its own code; inside an
             * open frameset it is InFrameset's. */
            if (!b.after_html) {
                if (b.after_frameset)
                    h_diag(&b, "unexpected-start-tag-after-frameset",
                           (size_t)(p - b.input_base),
                           "<%s> after </frameset>", name);
                else
                    h_diag(&b, "unexpected-start-tag-in-frameset",
                           (size_t)(p - b.input_base),
                           "<%s> inside <frameset>", name);
            }
            if (text < p) {
                LeptrisTextNode* t = h_text_node(&b, text, p);
                if (t) {
                    const char* c = leptris_text_get_content(t);
                    int ws = 1;
                    for (const char* q2 = c; *q2; q2++)
                        if (!h_is_ws(*q2)) {
                            ws = 0;
                            break;
                        }
                    if (ws) h_append(&b, (LeptrisNodeRef)t);
                }
            }
            while (q < end && *q != '>') q++;
            p = (q < end) ? q + 1 : end;
            text = p;
            continue;
        }

        /* Flush pending text before the element. */
        if (text < p) {
            LeptrisTextNode* t = h_text_node(&b, text, p);
            if (t) {
                /* 13.2.6.4.9: a WHITESPACE-ONLY run in a table
                 * context inserts into the current node WITHOUT
                 * the in-body reconstruct - no formatting clone
                 * wraps it (tricky01:6: the ws between
                 * </center> and <img> goes into the table). */
                const char* c = leptris_text_get_content(t);
                int tbl_ws = b.whatwg_foster && b.depth > 0 &&
                             h_id_table_ctx(
                                 b.open_id[b.depth - 1]);
                if (tbl_ws) {
                    for (const char* w2 = c; *w2; w2++)
                        if (*w2 != ' ' && *w2 != '\t' &&
                            *w2 != '\n' && *w2 != '\r') {
                            tbl_ws = 0;
                            break;
                        }
                }
                if (!tbl_ws) h_reconstruct(&b);
                h_append(&b, (LeptrisNodeRef)t);
            }
        }

        /* #659 "in select" (WHATWG 13.2.6.4.7): only the select
         * set is live inside an open <select> — every other
         * start tag is dropped; its text content joins the
         * select's text. */
        if (b.whatwg && h_in_select(&b) &&
            strcmp(name, "select") == 0) {
            /* 13.2.6.4.11: a <select> start tag inside a select
             * ACTS AS its end tag — no nesting (tests1:30).
             * #1771: html5lib reports unexpected-select-in-select. */
            h_diag(&b, "unexpected-select-in-select",
                   (size_t)(p - b.input_base),
                   "<select> inside <select> acts as an end tag");
            for (size_t d2 = b.depth; d2 > 0; d2--)
                if (strcmp(leptris_element_name(b.open[d2 - 1]),
                           "select") == 0) {
                    b.depth = d2 - 1;
                    break;
                }
            while (q < end && *q != '>') q++;
            p = (q < end) ? q + 1 : end;
            text = p;
            continue;
        }
        /* Customizable select (WPT webkit02/tests9/tests10/tests18):
         * arbitrary content is now allowed inside <select>; only the
         * dedicated select/option/optgroup and input/textarea rules
         * below change the insertion mode. Table-context tags with a
         * table below the select still close and reprocess. */
        if (b.whatwg && h_in_select(&b) &&
            (strcmp(name, "tr") == 0 ||
             strcmp(name, "td") == 0 ||
             strcmp(name, "th") == 0 ||
             strcmp(name, "tbody") == 0 ||
             strcmp(name, "thead") == 0 ||
             strcmp(name, "tfoot") == 0 ||
             strcmp(name, "caption") == 0 ||
             strcmp(name, "table") == 0)) {
            int sel_idx = -1, tbl_idx = -1;
            for (size_t d2 = b.depth; d2 > 0; d2--) {
                const char* on2 = leptris_element_name(b.open[d2 - 1]);
                if (!on2) break;
                if (sel_idx < 0 && strcmp(on2, "select") == 0)
                    sel_idx = (int)d2 - 1;
                if (strcmp(on2, "table") == 0) {
                    tbl_idx = (int)d2 - 1;
                    break;
                }
            }
            if (sel_idx >= 0 && tbl_idx >= 0 && sel_idx > tbl_idx)
                b.depth = (size_t)sel_idx;   /* pop; reprocess below */
        }

        /* 13.2.6.4.11: input/textarea in select close the select and
         * reprocess in body (webkit02:44: <select><input> leaves
         * input as a sibling). */
        if (b.whatwg && h_in_select(&b) &&
            (strcmp(name, "input") == 0 ||
             strcmp(name, "textarea") == 0)) {
            /* InSelect startTagInput (shared by input/keygen/
             * textarea) reports before popping the select
             * (tests7:14). */
            h_diag(&b, "unexpected-input-in-select",
                   (size_t)(p - b.input_base),
                   "<%s> inside <select>", name);
            for (size_t d2 = b.depth; d2 > 0; d2--)
                if (strcmp(leptris_element_name(b.open[d2 - 1]),
                           "select") == 0) {
                    b.depth = d2 - 1;
                    break;
                }
        }

        /* #659 "in head noscript" (scripting off): head content
         * stays inside the noscript; the first body-ish token
         * pops it and reprocesses at top level. */
        if (h_in_head_noscript(&b)) {
            if (strcmp(name, "html") == 0) {
                /* <html> inside head-noscript: attrs merge onto
                 * the html element; the tag is dropped. */
                h_stash_attrs(&b, q, end, b.html_attrs,
                              &b.html_attr_n);
                while (q < end && *q != '>') q++;
                p = (q < end) ? q + 1 : end;
                text = p;
                continue;
            }
            if (strcmp(name, "head") == 0 ||
                strcmp(name, "noscript") == 0) {
                while (q < end && *q != '>') q++;
                p = (q < end) ? q + 1 : end;
                text = p;
                continue;
            }
            int ns_ok = strcmp(name, "link") == 0 ||
                        strcmp(name, "meta") == 0 ||
                        strcmp(name, "style") == 0 ||
                        strcmp(name, "base") == 0 ||
                        strcmp(name, "basefont") == 0 ||
                        strcmp(name, "bgsound") == 0 ||
                        strcmp(name, "template") == 0 ||
                        strcmp(name, "script") == 0 ||
                        strcmp(name, "noframes") == 0;
            if (!ns_ok) b.depth--;   /* pop; reprocess below */
        }

        /* 13.2.6.4.7: a <form> start tag with the form pointer
         * already set (a form still open) is IGNORED - <form><form>
         * is one form (tests6:13); likewise inside a table
         * (tests20:46/47). </form> clears the pointer.
         *
         * html5lib reports both flavors: InTable startTagForm
         * always says unexpected-form-in-table (even when it
         * inserts), and InBody reports unexpected-start-tag for a
         * duplicate (tests20:48: <table><form></table><form>). */
        if (b.whatwg && strcmp(name, "form") == 0) {
            int in_tbl = b.depth > 0 &&
                         h_id_table_ctx(b.open_id[b.depth - 1]);
            if (!in_tbl && b.depth >= 2 &&
                b.open_ns[b.depth - 1] == H_NS_HTML &&
                b.open_id[b.depth - 1] == h_id_form &&
                b.open_ns[b.depth - 2] == H_NS_HTML &&
                b.open_id[b.depth - 2] == h_id_table)
                in_tbl = 1;   /* table > form wrapper */
            if (in_tbl)
                h_diag(&b, "unexpected-form-in-table",
                       (size_t)(p - b.input_base),
                       "<form> in table context");
            else if (b.form_open)
                h_diag(&b, "unexpected-start-tag",
                       (size_t)(p - b.input_base),
                       "<form> while a form is open");
        }
        if (b.whatwg && strcmp(name, "form") == 0 && b.form_open &&
            h_template_idx(&b) < 0) {
            /* The generic pre-element flush above already drained
             * the pending run. Template contents have their own
             * form-element-pointer scope, so nested <form> elements
             * inside <template> are allowed (template.dat:119-123). */
            while (q < end && *q != '>') q++;
            p = (q < end) ? q + 1 : end;
            text = p;
            continue;
        }

        /* html5lib startTagHtml: an <html> token processed once the
         * html/head/body phases exist is not the first start tag —
         * parse error non-html-root, then the attributes merge onto
         * the root (tests14:3/4/6, tests19:37/38/88, tests2:52-54). */
        if (b.whatwg && strcmp(name, "html") == 0 &&
            (b.html_seen || b.head_tag_seen || b.body_tag_seen ||
             b.after_body || b.body_seen)) {
            h_diag(&b, "non-html-root",
                   (size_t)(p - b.input_base),
                   "<html> after the root element exists");
        }
        /* 13.2.6.3: an <html> start tag inside content (never
         * seen yet, deep in a table/foreign subtree) merges attrs
         * and is ignored - no element (domjs-unsafe:36:
         * <table><colgroup><html> keeps colgroup empty). */
        if (b.whatwg && strcmp(name, "html") == 0 &&
            !b.html_seen && b.depth > 1) {
            h_stash_attrs(&b, q, end, b.html_attrs,
                          &b.html_attr_n);
            while (q < end && *q != '>') q++;
            p = (q < end) ? q + 1 : end;
            text = p;
            continue;
        }
        /* #659 second (or later) <html> start tag (tests19:37/38):
         * WHATWG merges the token's attributes onto the existing
         * html element and ignores the token itself. Applies in
         * every mode but "in template" (dropped wholesale above,
         * template.dat:64-67) and in-frameset. */
        if (b.whatwg && strcmp(name, "html") == 0 &&
            (b.html_seen || b.body_seen || b.body_tag_seen ||
             b.head_tag_seen || b.head_end_seen || b.after_body ||
             (h_in_select(&b) &&
              (b.body_seen || b.body_tag_seen || b.head_tag_seen)))) {
            if (text < p) {
                LeptrisTextNode* t = h_text_node(&b, text, p);
                if (t) h_append(&b, (LeptrisNodeRef)t);
            }
            h_stash_attrs(&b, q, end, b.html_attrs, &b.html_attr_n);
            while (q < end && *q != '>') q++;
            p = (q < end) ? q + 1 : end;
            text = p;
            continue;
        }

        /* 13.2.6.4.7: a <body> start tag once the body exists
         * (explicit or implied) is IGNORED - attributes merge onto
         * the body, frameset-ok clears, the tag itself disappears
         * (tests19:81: <div><body><frameset> keeps the body). */
        if (b.whatwg && strcmp(name, "body") == 0 && b.body_seen &&
            !b.frameset) {
            h_stash_attrs(&b, q, end, b.body_attrs, &b.body_attr_n);
            b.frameset_ok = 0;
            while (q < end && *q != '>') q++;
            p = (q < end) ? q + 1 : end;
            text = p;
            continue;
        }

        /* Table-structure-only start tags in body drop - "in
         * body" has no insertion rule for caption, col, colgroup,
         * head, tbody, td, tfoot, th, thead, tr (WHATWG 13.2.6.4
         * "any other start tag" path: parse error, ignore the
         * token, its content flows into body; tests25:7
         * <body><col>A keeps just "A", tests1:109's trailing
         * <colgroup> after </table> vanishes). Valid inside a
         * table/colgroup/template context - the in-table machinery
         * owns them there. */
        if (b.whatwg &&
            (strcmp(name, "col") == 0 ||
             strcmp(name, "colgroup") == 0 ||
             strcmp(name, "caption") == 0 ||
             strcmp(name, "head") == 0 ||
             strcmp(name, "tbody") == 0 ||
             strcmp(name, "td") == 0 ||
             strcmp(name, "tfoot") == 0 ||
             strcmp(name, "th") == 0 ||
             strcmp(name, "thead") == 0 ||
             strcmp(name, "tr") == 0)) {
            /* Foreign content inserts any start tag (the svg/math
             * breakout list does not include these names) — the
             * drop is an "in body" rule only. */
            int tbl_ctx = h_top_foreign(&b) ? 1 : 0;
            for (size_t d2 = b.depth; d2 > 0; d2--) {
                uint8_t oid2 = b.open_id[d2 - 1];
                if (oid2 == h_id_table || oid2 == h_id_colgroup ||
                    oid2 == h_id_template) {
                    tbl_ctx = 1;
                    break;
                }
            }
            if (!tbl_ctx) {
                /* InBody startTagMisplaced: caption/col/colgroup/
                 * head/tbody/td/tfoot/th/thead/tr in body is a
                 * parse error and the token is ignored
                 * (tests25:7 <body><col>A). */
                h_diag(&b, "unexpected-start-tag-ignored",
                       (size_t)(p - b.input_base),
                       "<%s> ignored in the body phase", name);
                /* The TOKEN is ignored - surrounding character
                 * tokens keep flowing into body (the html-merge
                 * flush pattern). */
                if (text < p) {
                    LeptrisTextNode* t = h_text_node(&b, text, p);
                    if (t) h_append(&b, (LeptrisNodeRef)t);
                }
                while (q < end && *q != '>') q++;
                p = (q < end) ? q + 1 : end;
                text = p;
                continue;
            }
        }
        /* <frame> outside a frameset body drops - "in body" has no
         * frame insertion rule (tests19:76: the frame that follows
         * an ignored <frameset> vanishes). */
        if (b.whatwg && strcmp(name, "frame") == 0 &&
            (!b.frameset || b.after_frameset)) {
            /* InBody reports the frame as a misplaced start tag
             * (tests25:10); the after-</frameset> phase names its
             * own code (the after-</html> phase is reported at the
             * start-tag dispatch). */
            if (!b.after_html) {
                if (!b.frameset)
                    h_diag(&b, "unexpected-start-tag-ignored",
                           (size_t)(p - b.input_base),
                           "<frame> ignored in the body phase");
                else
                    h_diag(&b, "unexpected-start-tag-after-frameset",
                           (size_t)(p - b.input_base),
                           "<frame> after </frameset>");
            }
            while (q < end && *q != '>') q++;
            p = (q < end) ? q + 1 : end;
            text = p;
            continue;
        }

        /* #659 foreign content (WHATWG 12.2.6.5). elem_ns is the
         * namespace the element this tag creates lands in. */
        int elem_ns = H_NS_HTML;
        if (b.whatwg) {
            int sns = h_start_ns(&b, name);
            if (sns != H_NS_HTML) {
                if (h_is_breakout(name) ||
                    (strcmp(name, "font") == 0 && h_font_break(q, end))) {
                    /* Breakout: pop the foreign scope, reprocess
                     * under HTML rules below. html5lib's foreign
                     * startTagOther reports the HTML element as
                     * unexpected in foreign content
                     * (tests9:15, tests10:14). */
                    h_diag(&b, "unexpected-html-element-in-foreign-content",
                           (size_t)(p - b.input_base),
                           "<%s> breaks out of foreign content", name);
                    while (b.depth > 0 &&
                           b.open_ns[b.depth - 1] != H_NS_HTML &&
                           !h_is_int_point(&b, b.depth - 1))
                        b.depth--;
                } else {
                    elem_ns = sns;
                }
            } else if (strcmp(name, "svg") == 0) {
                elem_ns = H_NS_SVG;
            } else if (strcmp(name, "math") == 0) {
                elem_ns = H_NS_MATH;
            }
        }

        /* Implied end tags this start tag triggers (HTML rules
         * only — foreign content has none). */
        if (elem_ns == H_NS_HTML) {
            /* html5lib startTagListItem/startTagBlock: an implied
             * close whose target is buried under a non-implied
             * element (div, article, ...) reports end-tag-too-early
             * on this START tag (tests2:11, tests3:20). One per
             * token, like the reference walk. */
            const char* implied_early = NULL;
            /* WHATWG: a dd/dt start closes the NEAREST open dd/dt
             * in default scope — sibling definition items even
             * with content in between (13.2.6.4.7, tests19:30:
             * <dd><optgroup><dd> -> dd>[optgroup] + sibling dd). */
            if (b.whatwg &&
                (tid == h_id_dd || tid == h_id_dt)) {
                for (size_t d = b.depth; d > 0; d--) {
                    uint8_t oid = b.open_id[d - 1];
                    if (oid == h_id_dd || oid == h_id_dt) {
                        for (size_t k = d; k < b.depth; k++) {
                            const char* an2 =
                                leptris_element_name(b.open[k]);
                            if (an2 && b.open_ns[k] == H_NS_HTML &&
                                !h_is_implied_end_name(an2)) {
                                implied_early = an2;
                                break;
                            }
                        }
                        b.depth = d - 1;
                        break;
                    }
                    if (h_dd_fence_lut[oid] ||
                        h_is_int_point(&b, d - 1))
                        break;
                }
            }
            /* 13.2.6.4.11: a li/dd/dt start tag closes the
             * previous li/dd/dt in LIST-ITEM scope — div, p and
             * formatting elements do NOT fence the scan (only the
             * scope boundaries + ol/ul do), so <li><div><li>
             * restarts the li (tests1:103). */
            if (b.whatwg_adopt &&
                (tid == h_id_li || tid == h_id_dd ||
                 tid == h_id_dt)) {
                for (size_t d = b.depth; d > 0; d--) {
                    uint8_t oid = b.open_id[d - 1];
                    if ((tid == h_id_li && oid == h_id_li) ||
                        (tid != h_id_li &&
                         (oid == h_id_dd || oid == h_id_dt))) {
                        if (!implied_early) {
                            for (size_t k = d; k < b.depth; k++) {
                                const char* an2 =
                                    leptris_element_name(b.open[k]);
                                if (an2 && b.open_ns[k] == H_NS_HTML &&
                                    !h_is_implied_end_name(an2)) {
                                    implied_early = an2;
                                    break;
                                }
                            }
                        }
                        b.depth = d - 1;
                        break;
                    }
                    if (tid == h_id_li &&
                        (oid == h_id_ol || oid == h_id_ul))
                        break;
                    if (h_li_fence_lut[oid] ||
                        h_is_int_point(&b, d - 1))
                        break;
                }
            }
            /* WHATWG: block starts close an open p in BUTTON
             * SCOPE — formatting elements do not fence the scan,
             * they stay dangling in the active formatting list
             * and reconstruct inside the new block. */
            if (b.whatwg_adopt && tid != H_ID_UNKNOWN &&
                (h_tag_infos[tid].closes & 1)) {
                for (size_t d = b.depth; d > 0; d--) {
                    uint8_t oid = b.open_id[d - 1];
                    if (oid == h_id_p) {
                        if (!implied_early) {
                            for (size_t k = d; k < b.depth; k++) {
                                const char* an2 =
                                    leptris_element_name(b.open[k]);
                                if (an2 && b.open_ns[k] == H_NS_HTML &&
                                    !h_is_implied_end_name(an2)) {
                                    implied_early = an2;
                                    break;
                                }
                            }
                        }
                        b.depth = d - 1;
                        break;
                    }
                    if (h_p_fence_lut[oid] ||
                        h_is_int_point(&b, d - 1))
                        break;
                }
            }
            if (b.whatwg && implied_early)
                h_diag(&b, "end-tag-too-early",
                       (size_t)(p - b.input_base),
                       "implied close crosses <%s>", implied_early);
            uint8_t tmpl_last_popped = H_ID_UNKNOWN;
            while (b.depth > 0) {
                uint8_t oid = b.open_id[b.depth - 1];
                if ((h_closes_ids(oid, tid) &&
                     !(b.whatwg &&
                       oid == h_id_option &&
                       tid == h_id_select)) ||
                    (b.whatwg && h_closes_ww_ids(oid, tid) &&
                     /* The optgroup hr/select closes are "in
                      * select" rules only - without an open
                      * select the select NESTS in the optgroup
                      * (tests1:35). */
                     !(!h_in_select(&b) &&
                       oid == h_id_optgroup &&
                       (tid == h_id_hr ||
                        tid == h_id_select)))) {
                    /* HTML quirks mode keeps <table> inside an open
                     * <p> (tests3:297, tests20:537); standards and
                     * limited-quirks close it (tests3:286,
                     * quirks01:1). Explicit <body> also closes it
                     * for the legacy shape. */
                    if (b.whatwg && b.quirks && !b.body_tag_seen &&
                        oid == h_id_p &&
                        tid == h_id_table)
                        break;
                    /* 13.2.6.4.11 "in cell": a nested <table> is
                     * CELL content - the cell fences the
                     * table-closes-table walk, the inner table
                     * nests inside the td (tests7:6; bare
                     * <table><table> still siblings, tests6:42). */
                    if (b.whatwg &&
                        tid == h_id_table &&
                        (oid == h_id_td || oid == h_id_th))
                        break;
                    /* html4/libxml2 parity: libxml2's htmlStartClose
                     * has no table-structure pair for newTag=table —
                     * a nested <table> start keeps the cell, row and
                     * section it sits in (the inner table nests in
                     * the td; leptris-ruby#729 Related). */
                    if (!b.whatwg && tid == h_id_table &&
                        (oid == h_id_td || oid == h_id_th ||
                         oid == h_id_tr || oid == h_id_tbody ||
                         oid == h_id_thead || oid == h_id_tfoot))
                        break;
                    /* #659 "in template" start-tag fence (13.2.4.2):
                     * an open template is a scope boundary — a start
                     * tag never pops it; table-context starts become
                     * template content instead (html5lib
                     * template.dat:28/32/36). */
                    if (b.whatwg && oid == h_id_template)
                        break;
                    tmpl_last_popped = oid;
                    if (b.whatwg && oid == h_id_table) {
                        /* The popped table's marker no longer
                         * fences the list: drop the topmost table
                         * marker so later character tokens can
                         * reconstruct the entries behind it
                         * (tricky01:8). */
                        for (int mi = b.afe_n - 1; mi >= 0; mi--)
                            if (b.afe_marker[mi] &&
                                b.afe_mkind[mi] == 1) {
                                h_afe_remove_idx(&b, mi);
                                break;
                            }
                    }
                    b.depth--;
                } else if (b.whatwg && tid == h_id_table) {
                    /* 13.2.6.4.7 "in body" table start: TABLE SCOPE
                     * - formatting/row/section elements do not fence
                     * it. Burst down to the open HTML table (crossing
                     * foreign subtrees and anything else), then the
                     * sibling rule applies (tests01:18, tricky01:8).
                     * td/th cells, template and the bare-shape <p>
                     * still stop it. */
                    int d5 = (int)b.depth, found = -1;
                    while (d5 > 0) {
                        uint8_t o5 = b.open_id[d5 - 1];
                        if (b.open_ns[d5 - 1] != H_NS_HTML) {
                            d5--;
                            continue;
                        }
                        if (o5 == h_id_td || o5 == h_id_th ||
                            o5 == h_id_template)
                            break;
                        if (o5 == h_id_p && !b.body_tag_seen)
                            break;
                        if (o5 == h_id_table) {
                            found = d5;
                            break;
                        }
                        d5--;
                    }
                    if (found > 0) {
                        b.depth = (size_t)found;
                        continue;
                    }
                    break;
                } else break;
            }
            /* #659: a section element this token just closed means
             * the new section/group token arrives in in-table mode
             * (gumbo in-table-body 3775: pop the open section,
             * switch to in-table, reprocess) — not a stray drop. */
            if (b.whatwg && tmpl_last_popped != H_ID_UNKNOWN &&
                b.depth > 0 &&
                b.open_id[b.depth - 1] == h_id_template &&
                (tmpl_last_popped == h_id_tbody ||
                 tmpl_last_popped == h_id_thead ||
                 tmpl_last_popped == h_id_tfoot ||
                 tmpl_last_popped == h_id_caption ||
                 tmpl_last_popped == h_id_colgroup))
                b.tmpl_mode[b.depth - 1] = H_TPLM_IN_TABLE;
        }

        /* #659 template content-level table tokens: the per-
         * template insertion mode governs wrapping/dropping
         * (13.2.6.4.10 — see h_tmpl_content_start). Runs BEFORE the
         * generic in-table synthesis, which no-ops on a template
         * top for the bare/pass actions. */
        int tmpl_act = 5;
        if (b.whatwg && elem_ns == H_NS_HTML && b.depth > 0) {
            const char* ttop =
                leptris_element_name(b.open[b.depth - 1]);
            if (ttop && strcmp(ttop, "template") == 0) {
                tmpl_act = h_tmpl_content_start(&b, name);
            } else {
                /* #659 in-body stray drop (template.dat:57): a
                 * table-context token inside a template with NO
                 * table-family element between here and the template
                 * is body content — in-body rules ignore it. */
                int ttype = strcmp(name, "tr") == 0 ||
                            strcmp(name, "td") == 0 ||
                            strcmp(name, "th") == 0 ||
                            strcmp(name, "tbody") == 0 ||
                            strcmp(name, "thead") == 0 ||
                            strcmp(name, "tfoot") == 0 ||
                            strcmp(name, "caption") == 0 ||
                            strcmp(name, "colgroup") == 0 ||
                            strcmp(name, "col") == 0;
                if (ttype) {
                    int ti2 = h_template_idx(&b);
                    if (ti2 >= 0) {
                        int tableish = 0;
                        for (int k = (int)b.depth - 1; k > ti2; k--) {
                            const char* an = leptris_element_name(
                                b.open[k]);
                            if (an &&
                                (strcmp(an, "table") == 0 ||
                                 strcmp(an, "tbody") == 0 ||
                                 strcmp(an, "thead") == 0 ||
                                 strcmp(an, "tfoot") == 0 ||
                                 strcmp(an, "tr") == 0 ||
                                 strcmp(an, "td") == 0 ||
                                 strcmp(an, "th") == 0 ||
                                 strcmp(an, "caption") == 0 ||
                                 strcmp(an, "colgroup") == 0 ||
                                 strcmp(an, "col") == 0)) {
                                tableish = 1;
                                break;
                            }
                        }
                        if (!tableish) tmpl_act = 1;
                    }
                }
            }
        }
        if (tmpl_act == 1) {
            if (text < p) {
                LeptrisTextNode* t = h_text_node(&b, text, p);
                if (t) h_append(&b, (LeptrisNodeRef)t);
            }
            while (q < end && *q != '>') q++;
            p = (q < end) ? q + 1 : end;
            text = p;
            continue;
        }
        if (tmpl_act == 2) {
            h_open_element(&b, "tr");
        } else if (tmpl_act == 3) {
            h_open_element(&b, "tbody");
        } else if (tmpl_act == 4) {
            h_open_element(&b, "tbody");
            h_open_element(&b, "tr");
        }

        /* #659 in-table wrapper synthesis (WHATWG 12.2.6.4, WHATWG
         * mode only): rows/cells/cols arriving directly under a
         * table get their tbody/tr/colgroup wrapper. libxml2/
         * Nokogiri keeps them bare — the html4 entry's parity
         * shape, unchanged here. */
        if (b.whatwg && elem_ns == H_NS_HTML && b.depth > 0) {
            /* Clear the stack back to a table context first: a
             * cell/row/group/caption start with stray elements
             * open ABOVE the table (a foster-parented <a>) pops
             * them before the wrapper synthesis runs. */
            {
                uint8_t top_id = b.open_id[b.depth - 1];
                /* A caption/col/colgroup start clears a
                 * row/section/cell back to the table - the new
                 * group is a TABLE child (tables01:13;
                 * tests1:108/109: each mid-table <col> closes
                 * the section and opens a fresh colgroup). */
                int rowish =
                    top_id == h_id_tbody ||
                    top_id == h_id_thead ||
                    top_id == h_id_tfoot ||
                    top_id == h_id_tr ||
                    top_id == h_id_td ||
                    top_id == h_id_th;
                int group_start =
                    strcmp(name, "caption") == 0 ||
                    strcmp(name, "col") == 0 ||
                    strcmp(name, "colgroup") == 0;
                /* A colgroup holds only col-group content: any
                 * OTHER start exits it (clears to the table,
                 * then fosters) - <colgroup><math> puts the math
                 * BEFORE the table (tests9:17/10:16). */
                int tableish =
                    top_id == h_id_table ||
                    (rowish && !group_start) ||
                    (top_id == h_id_caption &&
                     strcmp(name, "caption") != 0) ||
                    (top_id == h_id_colgroup &&
                     group_start &&
                     strcmp(name, "colgroup") != 0);
                /* 13.2.6.4.9 "in caption": a td/th/tr start pops
                 * the caption and reprocesses in table — the
                 * caption is NOT a table context for cells
                 * (tests6:16: <table><caption><td>). */
                if (top_id == h_id_caption &&
                    (strcmp(name, "td") == 0 ||
                     strcmp(name, "th") == 0 ||
                     strcmp(name, "tr") == 0))
                    tableish = 0;
                if (!tableish &&
                    (strcmp(name, "caption") == 0 ||
                     strcmp(name, "col") == 0 ||
                     strcmp(name, "colgroup") == 0 ||
                     strcmp(name, "tbody") == 0 ||
                     strcmp(name, "tfoot") == 0 ||
                     strcmp(name, "thead") == 0 ||
                     strcmp(name, "td") == 0 ||
                     strcmp(name, "th") == 0 ||
                     strcmp(name, "tr") == 0)) {
                    for (size_t d2 = b.depth; d2 > 0; d2--) {
                        uint8_t oid2 = b.open_id[d2 - 1];
                        /* #659 fence: a template between here and the
                         * table owns the token — no clearing past it
                         * (template-top no-ops the synthesis below). */
                        if (oid2 == h_id_template)
                            break;
                        if (oid2 == h_id_table) {
                            b.depth = d2;
                            break;
                        }
                        if (oid2 == h_id_tr &&
                            (strcmp(name, "td") == 0 ||
                             strcmp(name, "th") == 0)) {
                            b.depth = d2;
                            break;
                        }
                    }
                }
                /* 13.2.6.4.13 "in column group": a start that is
                 * NOT col/template exits the colgroup and
                 * reprocesses in table - the element then fosters
                 * before the table (tests18:13:
                 * <colgroup><plaintext>). */
                if (top_id == h_id_colgroup && !group_start &&
                    strcmp(name, "template") != 0) {
                    for (size_t d2 = b.depth; d2 > 0; d2--) {
                        uint8_t oid2 = b.open_id[d2 - 1];
                        if (oid2 == h_id_template)
                            break;
                        if (oid2 == h_id_table) {
                            b.depth = d2;
                            break;
                        }
                    }
                }
                /* Vendored-suite hidden-input placement: a hidden
                 * input starting on a form-over-table pops the
                 * (still empty) form and lands as the table's
                 * child - form stays empty, the PLAIN input that
                 * follows fosters to the body
                 * (html5test-com:20). */
                if (b.input_hidden_tag && b.depth >= 2 &&
                    b.open_ns[b.depth - 1] == H_NS_HTML &&
                    b.open_id[b.depth - 1] == h_id_form &&
                    b.open_ns[b.depth - 2] == H_NS_HTML &&
                    b.open_id[b.depth - 2] == h_id_table) {
                    b.depth--;
                    b.form_open = 0;
                }
            }
            const char* tn = leptris_element_name(b.open[b.depth - 1]);
            int is_body = h_ieq_raw(tn, "tbody") ||
                          h_ieq_raw(tn, "thead") ||
                          h_ieq_raw(tn, "tfoot");
            if (h_ieq_raw(tn, "table")) {
                if (strcmp(name, "tr") == 0) {
                    h_open_element(&b, "tbody");
                } else if (strcmp(name, "td") == 0 ||
                           strcmp(name, "th") == 0) {
                    h_open_element(&b, "tbody");
                    h_open_element(&b, "tr");
                } else if (strcmp(name, "col") == 0) {
                    h_open_element(&b, "colgroup");
                }
            } else if (is_body &&
                       (strcmp(name, "td") == 0 ||
                        strcmp(name, "th") == 0)) {
                h_open_element(&b, "tr");
            }
        }

        /* 13.2.6.4.13: a FOREIGN start exits a colgroup too -
         * the math/svg root fosters before the table (tests9:17:
         * <colgroup><math>, tests10:16: <colgroup><svg>). */
        if (b.whatwg && elem_ns != H_NS_HTML && b.depth > 0 &&
            b.open_ns[b.depth - 1] == H_NS_HTML &&
            b.open_id[b.depth - 1] == h_id_colgroup) {
            for (size_t d2 = b.depth; d2 > 0; d2--) {
                uint8_t oid2 = b.open_id[d2 - 1];
                if (oid2 == h_id_template) break;
                if (oid2 == h_id_table) {
                    b.depth = d2;
                    break;
                }
            }
        }

        /* #659 a/nobr start tags run the adoption agency first
         * when an open element of the same name is still in the
         * active formatting list (13.2.6.4.7) — the duplicate
         * closes before the new one opens. NOT inside a template:
         * the reference keeps them NESTED (template.dat:108:
         * <template><a><table><a> -> a > [a, table]). */
        int afe_dup_ok = h_template_idx(&b) < 0;
        if (afe_dup_ok && b.whatwg_adopt && elem_ns == H_NS_HTML &&
            (strcmp(name, "a") == 0 || strcmp(name, "nobr") == 0)) {
            int dup_found = 0;
            if (strcmp(name, "nobr") == 0) {
                /* Start tag nobr checks the OPEN STACK for an
                 * open nobr in scope (13.2.6.4.7), not the
                 * marker-fenced tail of the formatting list. */
                for (size_t d2 = b.depth; d2 > 0; d2--) {
                    const char* on2 = leptris_element_name(
                        b.open[d2 - 1]);
                    if (!on2) break;
                    if (strcmp(on2, "nobr") == 0) {
                        dup_found = 1;
                        break;
                    }
                    if (b.open_ns[d2 - 1] != H_NS_HTML ||
                        strcmp(on2, "applet") == 0 ||
                        strcmp(on2, "caption") == 0 ||
                        strcmp(on2, "table") == 0 ||
                        strcmp(on2, "td") == 0 ||
                        strcmp(on2, "th") == 0 ||
                        strcmp(on2, "marquee") == 0 ||
                        strcmp(on2, "object") == 0 ||
                        strcmp(on2, "template") == 0 ||
                        h_is_int_point(&b, (int)(d2 - 1)))
                        break;
                }
            } else {
                dup_found = h_afe_find_kind(&b, name) >= 0;
            }
            if (dup_found) {
                /* Scope guard: when the entry sits behind a scope
                 * terminator (a table above it), the duplicate
                 * close must NOT run - the new <a> simply inserts
                 * (and fosters out of the table, into the original
                 * a: tests1:91). */
                int ai0 = h_afe_find(&b, name);
                if (ai0 < 0) ai0 = h_afe_find_any(&b, name);
                if (ai0 < 0) ai0 = 0;
                LeptrisElement fe0 = b.afe[ai0];
                int ri0 = h_stack_find(&b, fe0);
                int dup_out_of_scope = 0;
                if (ri0 >= 0) {
                    for (size_t k = b.depth; k > (size_t)ri0 + 1;
                         k--) {
                        const char* kn =
                            leptris_element_name(b.open[k - 1]);
                        if (b.open_ns[k - 1] != H_NS_HTML ||
                            h_ieq_raw(kn, "applet") ||
                            h_ieq_raw(kn, "caption") ||
                            h_ieq_raw(kn, "table") ||
                            h_ieq_raw(kn, "td") ||
                            h_ieq_raw(kn, "th") ||
                            h_ieq_raw(kn, "marquee") ||
                            h_ieq_raw(kn, "object") ||
                            h_ieq_raw(kn, "template") ||
                            h_is_int_point(&b, (int)(k - 1))) {
                            dup_out_of_scope = 1;
                            break;
                        }
                    }
                }
                if (!dup_out_of_scope) {
                h_afe_end(&b, name, (size_t)(p - b.input_base));
                /* The agency's 8-iteration cap can leave the
                 * entry — the start-tag branch removes it
                 * unconditionally. */
                int ai = h_afe_find_kind(&b, name);
                if (ai >= 0) {
                    LeptrisElement fe = b.afe[ai];
                    h_afe_remove_idx(&b, ai);
                    int ri = h_stack_find(&b, fe);
                    if (ri >= 0) {
                        memmove(&b.open[ri], &b.open[ri + 1],
                                (b.depth - ri - 1) *
                                    sizeof(b.open[0]));
                        memmove(&b.open_ns[ri], &b.open_ns[ri + 1],
                                (b.depth - ri - 1));
                        b.depth--;
                    }
                }
                }
            }
        }
        /* #659 tests26:16 - a <button> start tag closes an open
         * button in scope first: implied end tags, pop through it
         * (13.2.6.4.7), then the new button inserts. */
        if (b.whatwg && elem_ns == H_NS_HTML &&
            strcmp(name, "button") == 0) {
            for (size_t d2 = b.depth; d2 > 0; d2--) {
                uint8_t oid2 = b.open_id[d2 - 1];
                if (oid2 == h_id_button) {
                    b.depth = d2 - 1;
                    break;
                }
                if (oid2 == h_id_applet ||
                    oid2 == h_id_caption ||
                    oid2 == h_id_table ||
                    oid2 == h_id_td ||
                    oid2 == h_id_th ||
                    oid2 == h_id_marquee ||
                    oid2 == h_id_object ||
                    oid2 == h_id_template ||
                    h_is_int_point(&b, d2 - 1))
                    break;
            }
        }
        /* #659 reconstruct the active formatting elements before
         * this insertion (13.2.6.4.7 reconstructs on character
         * tokens and on formatting/ordinary element starts — NOT
         * on the structural/head/block/table set). */
        if (b.whatwg_adopt && elem_ns == H_NS_HTML &&
            h_reconstructs(name)) {
            b.post_table_text = 0;
            h_reconstruct(&b);
        }

        LeptrisElement e = (elem_ns != H_NS_HTML)
                               ? h_open_foreign(&b, name, elem_ns)
                               : h_open_element_borrowed(&b, name, tid);
        if (!e) goto done;
        if (strcmp(name, "html") == 0) {
            b.html_seen = 1;
            b.html_tag_seen = 1;
        }
        if (b.whatwg && strcmp(name, "table") == 0)
            h_afe_table_marker_push(&b);   /* </table> (78) */
        if (strcmp(name, "form") == 0) b.form_open = 1;
        if (b.whatwg && elem_ns == H_NS_HTML &&
            strcmp(name, "template") == 0 && b.depth > 0) {
            b.tmpl_mode[b.depth - 1] = H_TPLM_TEMPLATE;
        }

        /* Attributes. */
        int self_closing = 0;
        for (;;) {
            while (q < end && h_is_ws(*q)) q++;
            if (q >= end) break;
            if (*q == '>') { q++; break; }
            if (*q == '/') {
                /* '/' then '>' = self-closing; a bare '/' is
                 * ignored (HTML does not use it otherwise). */
                if (q + 1 < end && q[1] == '>') {
                    self_closing = 1;
                    q += 2;
                    break;
                }
                /* Tokenizer self-closing-start-tag: a solidus not
                 * followed by '>' reports and reprocesses in
                 * before-attribute-name (tests2:58). */
                if (b.whatwg)
                    h_diag(&b,
                           "unexpected-character-after-solidus-in-tag",
                           (size_t)(q - b.input_base),
                           "'/' before an attribute name");
                q++;
                continue;
            }
            const char* as = q;
            while (q < end && h_attrname_lut[(unsigned char)*q]) q++;
            size_t alen = (size_t)(q - as);
            if (!alen) { q++; continue; }
            char* aname = h_pooled_lower(b.pool, as, alen);
            if (!aname) goto done;
            if ((elem_ns == H_NS_SVG || elem_ns == H_NS_MATH) &&
                strcmp(aname, "data-moxml-fctx-root") == 0) {
                b.fctx_active = 1;
                b.fctx_ns = elem_ns;
                b.fctx_base = b.depth > 0 ? b.depth - 1 : 0;
            }
            const char* vs = NULL;
            size_t vlen = 0;
            const char* scan = q;
            while (scan < end && h_is_ws(*scan)) scan++;
            if (scan < end && *scan == '=') {
                scan++;
                while (scan < end && h_is_ws(*scan)) scan++;
                if (scan < end && (*scan == '\'' || *scan == '"')) {
                    char quote = *scan++;
                    vs = scan;
                    while (scan < end && *scan != quote) scan++;
                    vlen = (size_t)(scan - vs);
                    if (scan >= end) {
                        /* #1771: the quote never closed — 13.2.5
                         * eof-in-tag. */
                        h_diag(&b, "eof-in-tag",
                               (size_t)(as - b.input_base),
                               "attribute value at EOF is "
                               "unterminated");
                    }
                    if (scan < end) scan++;
                } else {
                    vs = scan;
                    while (scan < end && !h_is_ws(*scan) && *scan != '>')
                        scan++;
                    vlen = (size_t)(scan - vs);
                }
                q = scan;
            } else {
                /* Minimized attribute: value = name (checked). */
                vs = NULL;
            }
            char* aval;
            if (vs) {
                aval = h_decode_ex(b.pool, vs, vs + vlen, 1,
                                   b.whatwg, NULL);
            } else {
                /* Minimized (boolean) attribute: value is the EMPTY
                 * string (html5lib/Nokogiri DOM: checked=""). */
                aval = (char*)"";
            }
            if (aval) {
                /* #1771: a same-named attribute is ignored (first
                 * value wins, 13.2.5.3 duplicate-attribute). */
                if (leptris_element_attribute(e, aname))
                    h_diag(&b, "duplicate-attribute",
                           (size_t)(as - b.input_base),
                           "duplicate attribute '%s' ignored; first "
                           "value wins", aname);
                /* #659: foreign attribute-name adjustment
                 * (viewBox, definitionURL, ...). */
                const char* aadj =
                    elem_ns != H_NS_HTML ? h_attr_name(elem_ns, aname)
                                         : NULL;
                leptris_element_add_attribute(
                    e, leptris_sv_from_cstr(aadj ? aadj : aname),
                    leptris_sv_from_cstr(aval), b.pool);
            }
        }

        /* Raw-text elements consume until their close tag (HTML
         * tokenizer switch only — foreign <script>/<style> are
         * ordinary foreign elements). #659: <plaintext> is
         * raw-to-EOF (WHATWG — it has no close form). */
        int raw_name = h_is_raw(name) ||
                       (b.whatwg &&
                        (strcmp(name, "plaintext") == 0 ||
                         strcmp(name, "noframes") == 0 ||
                         strcmp(name, "title") == 0 ||
                         strcmp(name, "textarea") == 0 ||
                         strcmp(name, "iframe") == 0 ||
                         strcmp(name, "noembed") == 0 ||
                         strcmp(name, "xmp") == 0));
        if (raw_name && !self_closing && elem_ns == H_NS_HTML) {
            const char* rs = q;
            int eof_fffd = 0;   /* script EOF: escaped-family tail */
            if (strcmp(name, "plaintext") == 0) {
                /* 13.2.5.5 PLAINTEXT: raw to EOF - a literal
                 * </plaintext> is CONTENT, not a close
                 * (tests18:13: the tail "</plaintext>" is the
                 * text; tests18:23: "a</plaintext>b"). */
                rs = end;
            } else if (b.whatwg && strcmp(name, "script") == 0) {
                /* 13.2.5.5-.33 via the state machine: the close
                 * boundary and the EOF classification are exact. */
                rs = h_script_scan(rs, end, &eof_fffd);
            } else {
                /* Lever 1 phase 2 (TODO.max-perf): memchr jumps to
                 * each '<' instead of stepping per byte - raw bodies
                 * (script/style text) are exactly where this scan
                 * runs longest. */
                while (rs < end) {
                    const void* lt2 = memchr(rs, '<', (size_t)(end - rs));
                    if (!lt2) {
                        rs = end;
                        break;
                    }
                    rs = (const char*)lt2;
                    if (rs + 2 + nlen + 1 <= end && rs[1] == '/') {
                        size_t i = 0;
                        for (; i < nlen; i++)
                            if (h_lower(rs[2 + i]) != name[i]) break;
                        /* 13.2.5.9: the close needs a proper-name
                         * boundary - `</style"` is TEXT
                         * (tests2:47: the CSS string keeps
                         * "</style" inside). */
                        if (i == nlen) {
                            char bnd = rs[2 + nlen];
                            if (bnd == ' ' || bnd == '\t' ||
                                bnd == '\n' || bnd == '\r' ||
                                bnd == '>' || bnd == '/')
                                break;
                        }
                    }
                    rs++;
                }
            }
            if (rs > q) {
                /* 13.2.6.4.7: character tokens reconstruct the
                 * active formatting list even inside plaintext -
                 * <p><a><plaintext>b clones the a INTO the
                 * plaintext, the text lands in the clone
                 * (tests19:102). */
                int pt_recon = 0;
                if (b.whatwg_adopt &&
                    strcmp(name, "plaintext") == 0) {
                    h_reconstruct(&b);
                    pt_recon = 1;
                }
                /* With a reconstruction the insertion point is
                 * the CLONE - the text lands inside it. */
                LeptrisElement et =
                    (pt_recon && b.depth > 0)
                        ? b.open[b.depth - 1] : e;
                /* RCDATA (title/textarea) decodes entities and
                 * textarea drops one leading newline (13.2.6.2
                 * authoring convenience); the rest is raw. */
                const char* cs = q;
                size_t clen = (size_t)(rs - q);
                if (b.whatwg &&
                    (strcmp(name, "title") == 0 ||
                     strcmp(name, "textarea") == 0)) {
                    if (strcmp(name, "textarea") == 0 && *cs == '\n') {
                        cs++;
                        clen--;
                    }
                    size_t dlen = 0;
                    char* dec = h_decode_ex(b.pool, cs, cs + clen, 0,
                                            b.whatwg, &dlen);
                    if (dec && dlen) {
                        LeptrisTextNode* t = leptris_text_create(
                        dec, dlen, b.pool, b.doc);
                        if (t)
                            leptris_element_append_child_internal_doc(
                                e, (LeptrisNodeRef)t, b.doc);
                    }
                } else if (b.whatwg) {
                    char* mapped =
                        h_nul_fffd_copy(b.pool, cs, clen, eof_fffd);
                    if (mapped && mapped[0]) {
                        LeptrisTextNode* t = leptris_text_create(
                            mapped, strlen(mapped), b.pool, b.doc);
                        if (t)
                            leptris_element_append_child_internal_doc(
                                et, (LeptrisNodeRef)t, b.doc);
                    }
                } else {
                    LeptrisTextNode* t = leptris_text_create(
                        cs, clen, b.pool, b.doc);
                    if (t)
                        leptris_element_append_child_internal_doc(
                            et, (LeptrisNodeRef)t, b.doc);
                }
            }
            /* Skip past the close tag - quote-aware: a quoted
             * attribute value in the close tag (</script foo=">")
             * must not end it (scriptdata01:7). */
            const char* cq = rs;
            char cquote = 0;
            int cafter_eq = 0;
            while (cq < end) {
                if (cquote) {
                    if (*cq == cquote) cquote = 0;
                } else if (*cq == '=') {
                    cafter_eq = 1;
                } else if (!h_is_ws(*cq)) {
                    if (cafter_eq &&
                        (*cq == '"' || *cq == '\''))
                        cquote = *cq;
                    else if (*cq == '>')
                        break;
                    cafter_eq = 0;
                }
                cq++;
            }
            p = (cq < end) ? cq + 1 : end;
            /* #1771: the element never closed at EOF — either the
             * raw scan consumed to EOF without a close tag, or the
             * close tag itself is unterminated (</script foo= —
             * tests16:11-60). html5lib's named variant for the
             * strict containers, the generic one for the RCDATA
             * pair (mapping mined from the corpus: script/style/
             * xmp/noframes/noembed/iframe -> named; textarea/
             * title -> generic; plaintext has no close form and
             * never reports). Judged here, before the pop. */
            if (b.whatwg && cq >= end &&
                strcmp(name, "plaintext") != 0) {
                int named = strcmp(name, "textarea") != 0 &&
                            strcmp(name, "title") != 0;
                h_diag(&b,
                       named ? "expected-named-closing-tag-but-got-eof"
                             : "expected-closing-tag-but-got-eof",
                       (size_t)(end - b.input_base),
                       "raw-text element <%s> left open at end of "
                       "input",
                       name);
            }
            /* PLAINTEXT has no close form: it is still open at
             * EOF, so InBody processEOF reports the unclosed
             * element (tests18:2-7, tests19:6). */
            if (b.whatwg && cq >= end && strcmp(name, "plaintext") == 0)
                h_diag(&b, "expected-closing-tag-but-got-eof",
                       (size_t)(end - b.input_base),
                       "plaintext reaches end of input");
            b.depth--;   /* the raw element is complete */
            text = p;
            continue;
        }

        /* #659 active formatting list: formatting elements push
         * their entry; applet/object/marquee/td/th/caption open a
         * marker scope (13.2.4.3). */
        if (b.whatwg_adopt && elem_ns == H_NS_HTML &&
            !(self_closing || (tinfo && (tinfo->fo_void & 1)))) {
            if (h_is_formatting(name)) {
                h_afe_push(&b, e);
            } else if (strcmp(name, "applet") == 0 ||
                       strcmp(name, "marquee") == 0 ||
                       strcmp(name, "object") == 0 ||
                       strcmp(name, "td") == 0 ||
                       strcmp(name, "th") == 0 ||
                       strcmp(name, "caption") == 0) {
                h_afe_marker_push(&b);
            }
        }
        /* 13.2.5: a solidus on an HTML-namespace start tag sets the
         * self-closing flag, but the flag is IGNORED for non-void
         * HTML elements (parse error, div stays open -
         * webkit01:46). Only foreign self-closing elements pop.
         * html4 keeps libxml2's honored-slash shape. */
        if ((tinfo && (tinfo->fo_void & 1)) ||
            (self_closing &&
             (elem_ns != H_NS_HTML || !b.whatwg)))
            b.depth--;
        p = q;
        text = p;
        /* 13.2.6.4.7: a single U+000A immediately after <pre>,
         * <listing>, or <textarea> is IGNORED (the serializer
         * re-indents these elements; tests3:5-8). One-shot byte
         * skip at open time. */
        if (b.whatwg && !self_closing && p < end &&
            (strcmp(name, "pre") == 0 || strcmp(name, "listing") == 0 ||
             strcmp(name, "textarea") == 0)) {
            if (*p == '\n') {
                p++;
                text = p;
            } else if (p + 5 <= end && p[0] == '&' && p[1] == '#') {
                /* Entity-encoded newline: &#10; / &#x0a; forms
                 * (tests3:12). */
                const char* e2 = p + 2;
                int hex = (*e2 == 'x' || *e2 == 'X');
                if (hex) e2++;
                int val = 0, nd = 0;
                if (hex) {
                    while (e2 < end) {
                        char hc = *e2;
                        int hv =
                            (hc >= '0' && hc <= '9')
                                ? hc - '0'
                                : ((hc | 0x20) >= 'a' &&
                                   (hc | 0x20) <= 'f')
                                      ? (hc | 0x20) - 'a' + 10
                                      : -1;
                        if (hv < 0) break;
                        val = val * 16 + hv;
                        e2++;
                        nd++;
                    }
                } else {
                    while (e2 < end && *e2 >= '0' && *e2 <= '9') {
                        val = val * 10 + (*e2 - '0');
                        e2++;
                        nd++;
                    }
                }
                if (nd > 0 && val == 10 && e2 < end && *e2 == ';') {
                    p = e2 + 1;
                    text = p;
                }
            }
        }
    }

    /* Trailing text. */
    /* #1771: a trailing character run in the doctype-less initial
     * insertion mode is expected-doctype-but-got-chars too — the
     * loop-internal judge only runs at markup boundaries. */
    if (b.whatwg && !b.left_initial && !doc->doctype && text < end)
        h_initial_chars_diag(&b, text, end);
    if (text < end) {
        LeptrisTextNode* t = h_text_node(&b, text, end);
        if (t) {
            /* #659 after </html> with a frameset body, non-ws text
             * reprocesses into the frameset and drops (13.2.6.4.18,
             * tests19:41/42). Whitespace stays an html child after
             * the frameset (13.2.6.4.19, tests6:46). */
            const char* c = leptris_text_get_content(t);
            int drop = 0;
            if (b.whatwg && b.after_html && b.frameset) {
                for (const char* w = c; *w; w++)
                    if (*w != ' ' && *w != '\t' &&
                        *w != '\n' && *w != '\r') {
                        drop = 1;
                        break;
                    }
                /* AfterAfterFrameset processCharacters reports
                 * expected-eof-but-got-char for every non-space
                 * character (tests19:41). */
                if (drop)
                    h_diag(&b, "expected-eof-but-got-char",
                           (size_t)(text - b.input_base),
                           "characters after </html> in the frameset"
                           " phase");
            }
            if (!drop) {
                if (!b.post_table_text) h_reconstruct(&b);
                h_append(&b, (LeptrisNodeRef)t);
            }
        }
    }

done:
    ;
    /* Nothing appended (empty input, stray end tags only, doctype
     * only) is NOT an error in lenient HTML mode: the wrapper
     * synthesis below yields the empty Nokogiri shape. */
    /* #1771: html5lib's InBody processEOF (html5parser.py:958):
     * ONE expected-closing-tag-but-got-eof iff ANY open element is
     * outside the allowed set {dd,dt,li,p,tbody,td,tfoot,th,thead,
     * tr,body,html} — li/p/table scaffolding does not count
     * (tests1:34), address/applet/div do (blocks.dat:1,
     * tests20:96-class). AfterBody's processEOF is silent
     * (html5parser.py:2533) and its non-wsCharacters rule flips the
     * phase back to in-body — the builder's after_body/after_body_done
     * pair is exactly that state. A raw-text container got its own
     * variant at the raw branch already (that branch pops the
     * element). Judged BEFORE the wrapper synthesis tears the open
     * stack down. */
    if (b.whatwg && b.depth > 0) {
        static uint8_t k_allowed[256];
        static int allowed_init;
        if (!allowed_init) {
            /* id tables are lazily initialized once; these ids are
             * stable for the process lifetime */
            uint8_t ids[] = {h_id_p, h_id_li, h_id_dd, h_id_dt,
                             h_id_tbody, h_id_td, h_id_tfoot,
                             h_id_th, h_id_thead, h_id_tr,
                             h_id_body, h_id_html};
            for (size_t k = 0; k < sizeof(ids) / sizeof(ids[0]); k++)
                k_allowed[ids[k]] = 1;
            allowed_init = 1;
        }
        for (size_t k = 0; k < b.depth; k++) {
            uint8_t id = b.open_id[k];
            if (id == h_id_html || id == h_id_head || id == h_id_body)
                continue;
            if (!k_allowed[id]) {
                h_diag(&b, "expected-closing-tag-but-got-eof",
                       b.input_len,
                       "elements left open at end of input");
                break;
            }
        }
    }
    /* Nokogiri document shape (#659): with no explicit <html>,
     * synthesize <html><head></head><body>content</body></html> —
     * the document model is single-rooted, and libxml2's
     * htmlParseDocument does the same. An input <html> element is
     * honored as-is (head/body inside it stay untouched). */
    int has_html = 0;
    for (LeptrisNodeRef c = b.top_head; c;
         c = leptris_node_get_next_sibling(c)) {
        if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT &&
            h_ieq_raw(leptris_element_name((LeptrisElement)c), "html")) {
            has_html = 1;
            break;
        }
    }
    if (!has_html) {
        /* EOF closes every open element (never fails the parse),
         * and the parsed chain moves under a fresh <html>. */
        b.depth = 0;
        LeptrisNodeRef orig_head = b.top_head;
        b.top_head = NULL;
        b.top_tail = NULL;
        LeptrisElement html = h_open_named(&b, "html", 0);
        if (!html) {
            if (status) *status = LEPTRIS_ERROR_MEMORY;
            leptris_document_free(doc);
            return NULL;
        }
        h_split_head_body(&b, html, orig_head);
        b.top_head = (LeptrisNodeRef)html;
        b.top_tail = (LeptrisNodeRef)html;
        b.root = html;
    } else {
        /* Explicit <html>: it is the root; keep top-level order
         * (prolog comments before it stay in the chain). */
        for (LeptrisNodeRef c = b.top_head; c;
             c = leptris_node_get_next_sibling(c)) {
            if (leptris_node_get_type(c) == LEPTRIS_NODE_TYPE_ELEMENT) {
                b.root = (LeptrisElement)c;
                break;
            }
        }
        /* #659 WHATWG: the same head/body split applies inside an
         * explicit <html> — lift the leading head run, wrap the
         * rest (an explicit <head>/<body> child keeps the rest in
         * place; the ensure step below adds what is missing).
         * libxml2 keeps explicit-html children untouched. */
        if (b.whatwg_head_set && b.root &&
            h_ieq_raw(leptris_element_name(b.root), "html") &&
            leptris_node_first_child((LeptrisNodeRef)b.root)) {
            h_split_head_body(&b, b.root,
                              leptris_node_first_child(
                                  (LeptrisNodeRef)b.root));
        }
    }

    /* #659 WHATWG: every document is html>[head, body] — head
     * possibly empty — whatever the bare structural tags looked
     * like. The html4/libxml2 mode keeps its shape (no empty
     * head/body; Nokogiri's <html></html>). */
    if (b.whatwg_head_set && b.root &&
        h_ieq_raw(leptris_element_name(b.root), "html")) {
        int has_head = 0, has_body = 0;
        for (LeptrisNodeRef c =
                 leptris_node_first_child((LeptrisNodeRef)b.root);
             c; c = leptris_node_get_next_sibling(c)) {
            if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT)
                continue;
            const char* cn = leptris_element_name((LeptrisElement)c);
            if (h_ieq_raw(cn, "head"))
                has_head = 1;
            else if (h_ieq_raw(cn, "body") || h_ieq_raw(cn, "frameset"))
                has_body = 1;
        }
        if (!has_body)
            h_new_child(&b, b.root, b.frameset ? "frameset" : "body");
        if (!has_head) {
            /* Create WITHOUT attaching (h_open_named appends to the
             * top chain) — head splices in AFTER any html prefix
             * (before-head comments, tests19:2/3) and before the
             * synthesized body. */
            LeptrisStringView nv = leptris_sv_from_cstr("head");
            LeptrisElement head = leptris_element_create_with_view(nv, b.pool);
            if (head) {
                leptris_root_doc_register(head, b.doc);
                /* Leading comment/PI nodes are the html prefix —
                 * head goes between the prefix and the first
                 * element child (the synthesized/explicit body). */
                LeptrisNodeRef prev = NULL;
                LeptrisNodeRef c =
                    leptris_node_first_child((LeptrisNodeRef)b.root);
                while (c && leptris_node_get_type(c) !=
                               LEPTRIS_NODE_TYPE_ELEMENT) {
                    prev = c;
                    c = leptris_node_get_next_sibling(c);
                }
                leptris_node_set_next_sibling((LeptrisNodeRef)head, c);
                if (prev)
                    leptris_node_set_next_sibling(prev,
                                                  (LeptrisNodeRef)head);
                else
                    leptris_elem_set_first_child(b.root,
                                                 (LeptrisNodeRef)head);
                if (!c) leptris_elem_set_last_child(b.root,
                                                    (LeptrisNodeRef)head);
                leptris_element_set_parent(head, b.root);
                elem_child_count_inc(b.root);
            }
        }
    }
    /* #659: the dropped structural <head>/<body> tags' attrs land
     * on the synthesized elements; <html> attrs (from a structural
     * or head-noscript <html> token) land on the root. */
    if (b.whatwg && b.root &&
        h_ieq_raw(leptris_element_name(b.root), "html")) {
        if (b.html_attr_n)
            h_apply_attrs(&b, b.root, b.html_attrs, b.html_attr_n);
        for (LeptrisNodeRef c =
                 leptris_node_first_child((LeptrisNodeRef)b.root);
             c; c = leptris_node_get_next_sibling(c)) {
            if (leptris_node_get_type(c) != LEPTRIS_NODE_TYPE_ELEMENT)
                continue;
            const char* cn = leptris_element_name((LeptrisElement)c);
            if (b.head_attr_n && h_ieq_raw(cn, "head"))
                h_apply_attrs(&b, (LeptrisElement)c, b.head_attrs,
                              b.head_attr_n);
            else if (b.body_attr_n &&
                     (h_ieq_raw(cn, "body") || h_ieq_raw(cn, "frameset")))
                h_apply_attrs(&b, (LeptrisElement)c, b.body_attrs,
                              b.body_attr_n);
        }
    }
    /* #1771: EOF in the doctype-less initial insertion mode is
     * expected-doctype-but-got-eof (13.2.6.4.1) — empty and
     * whitespace-only documents included. */
    if (b.whatwg && !b.left_initial && !doc->doctype)
        h_diag(&b, "expected-doctype-but-got-eof", b.input_len,
               "document ended without a DOCTYPE");
    doc->new_dom_root = b.root;
    leptris_root_doc_register(b.root, doc);
    if (b.prolog_head) {
        leptris_node_set_next_sibling(b.prolog_tail,
                                      (LeptrisNodeRef)b.top_head);
        doc->doc_children_head = b.prolog_head;
    } else {
        doc->doc_children_head = (LeptrisNodeRef)b.top_head;
    }
    doc->doc_children_tail = b.top_tail;
    if (b.epilog_first && b.root) {
        /* Past-</html> epilog: document-level siblings of the
         * root, always last (tests18:34). */
        if (b.top_tail)
            leptris_node_set_next_sibling(b.top_tail,
                                          b.epilog_first);
        else
            leptris_node_set_next_sibling((LeptrisNodeRef)b.root,
                                          b.epilog_first);
        b.top_tail = b.epilog_last;
        doc->doc_children_tail = b.top_tail;
    }
    if (b.whatwg && b.root)
        h_sync_selectedcontent(doc, b.pool, b.root, 0);
    return doc;
}

LEPTRIS_API LeptrisDocument leptris_parse_html_string(
    const char* buf, size_t len, LeptrisStatus* status) {
    /* #659: THE WHATWG ENGINE — the full "in head" set lifts into
     * the implied head (script/style/noscript/template/...). The
     * html5lib corpus is this entry's conformance meter. */
    return html_parse_shared(buf, len, status, 1, LEPTRIS_PARSE_DEFAULT);
}

LEPTRIS_API LeptrisDocument leptris_parse_html4_string(
    const char* buf, size_t len, LeptrisStatus* status) {
    /* #659: libxml2/Nokogiri compatibility — leading script/style
     * stay in body (title/meta/link/base still lift). The
     * committed Nokogiri reference trees measure this entry. */
    return html_parse_shared(buf, len, status, 0, LEPTRIS_PARSE_DEFAULT);
}

LEPTRIS_API LeptrisDocument leptris_parse_html_string_flags(
    const char* buf, size_t len, LeptrisParseFlags flags,
    LeptrisStatus* status) {
    /* #1771: the WHATWG engine with per-call options — the parse-
     * lint bit rides here. */
    return html_parse_shared(buf, len, status, 1, flags);
}

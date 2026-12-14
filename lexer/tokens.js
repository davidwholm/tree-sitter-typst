// The lexical tokens of the Typst grammar: the input of lexer/generate.js,
// which compiles them to a DFA in src/lexer.h, and of grammar.js, which
// declares each one as an external token.  The scanner (src/scanner.c)
// does all lexing: its own context-sensitive tokens first, then these.
//
// Each token is matched as tree-sitter's own lexer would match it among
// the tokens valid in a parse state:
//
//   1. higher `prec` wins, even over a longer match;
//   2. then the longer match;
//   3. then a plain string over a pattern (`str` over `re`);
//   4. then the token listed first here.
//
// Fields:
//   name     the external symbol in grammar.js
//   str/re   a literal string, or a pattern (see generate.js for the
//            syntax; \p{XID_Start} and \p{XID_Continue} are supported)
//   prec     explicit precedence (default 0)
//   alias    the node it shows as in trees: a string for anonymous
//            nodes; absent for named tokens (named after `name`) and
//            hidden ones (whose name starts with "_")
//   keyword  matched only as a whole word: the scanner lexes an
//            identifier and turns it into the keyword when valid
//   modes    where the token is lexed: t(ext, i.e. markup), m(ath), c(ode);
//            when no valid token matches, the scanner lexes one of the
//            modes of the parse state for the parser to recover from
//   variant  a special-purpose twin of a general token (same text): left
//            out when nothing valid matches and the scanner lexes an
//            invalid token for the parser to recover from
//   recovery false for the tokens not lexed after a syntax error: those
//            tree-sitter leaves out of its error recovery state, for
//            they conflict with tokens that conflict with no other
//
// Patterns, shared by grammar.js:
const LB = '([\\n\\v\\f\\x85\\u2028\\u2029]|\\r\\n?)';
const SP = '[\\t\\x20\\xa0\\u1680\\u2000-\\u200a\\u202f\\u205f\\u3000]';
const NOT_WS = '[^\\f\\r\\n\\t\\v\\x20\\x85\\xa0\\u1680\\u2000-\\u200a\\u2028\\u2029\\u202f\\u205f\\u3000]';

const tokens = [
  // Identifiers, and the keywords recognised among them.
  { name: '_l_ident', modes: 'c', re: '[\\p{XID_Start}_][\\p{XID_Continue}\\-]*', word: true },

  // Markup.
  { name: 'parbreak', modes: 't', recovery: false, re: `${LB}(${SP}*${LB})+` },
  { name: '_l_escape', modes: 'tmc', re: '\\\\u\\{[0-9a-fA-F]*\\}|\\\\' + NOT_WS },
  { name: '_l_url_scheme', modes: 't', recovery: false, re: 'https?://' },
  { name: '_lb', modes: '', re: LB },
  { name: 'linebreak', modes: 'tm', re: '\\\\' },
  { name: 'quote', modes: 't', re: '"|\'' },
  { name: '_l_text', modes: 't', re: '.' },
  { name: '_l_colon', modes: 'tmc', str: ':', alias: ':' },
  { name: '_l_backtick', modes: 'tc', str: '`', alias: '`' },
  { name: 'shorthand', modes: 't', recovery: false, prec: 1, re: '--|---|-\\?|~|\\.\\.\\.' },
  { name: '_l_dollar', modes: 'tmc', str: '$', alias: '$' },

  // Math.
  { name: '_l_math_align', modes: 'm', str: '&', alias: '&' },
  { name: '_l_math_rpar', modes: 'm', variant: true, prec: 2, str: ')', alias: ')' },
  { name: '_l_math_lpar', modes: 'm', variant: true, prec: 1, str: '(', alias: '(' },
  { name: '_l_math_ldlm', modes: 'm', recovery: false, re: '\\(|\\[|\\{|\\[\\|', alias: '(' },
  { name: '_l_math_orph', modes: 'm', recovery: false, re: '\\)|\\]|\\}|\\|\\]|\\|\\||\\|' },
  { name: '_l_math_number', modes: 'm', recovery: false, re: '[0-9]+(\\.[0-9]+)?' },
  { name: '_l_math_root', modes: 'm', re: '√|∛|∜' },
  { name: '_l_bang', modes: 'm', str: '!', alias: '!' },
  { name: '_l_caret', modes: 'm', str: '^', alias: '^' },
  { name: '_l_underscore', modes: 'm', str: '_', alias: '_' },
  { name: '_l_comma', modes: 'mc', str: ',', alias: ',' },
  { name: '_l_semi', modes: 'mc', str: ';', alias: ';' },
  {
    name: '_l_math_shorthand', modes: 'm', recovery: false, prec: 1, re: [
      // arrows
      '==>', '=>', '->', '\\|->', '->>', '-->', '~>', '~~>',
      '<==', '<-', '<<-', '<--',
      '<->', '<-->', '<=>', '<==>',
      // comparisons
      ':=', '::=', '=:', '!=',
      '<=', '<<', '<<<',
      '>=', '>>', '>>>',
      // other
      '\\.\\.\\.',
    ].join('|'),
  },
  { name: '_l_math_symbol', modes: 'm', prec: -1, re: '.' },

  // Code.
  { name: '_l_hash', modes: 'tmc', str: '#', alias: '#' },
  { name: '_l_true', modes: 'c', str: 'true', alias: 'true', keyword: true },
  { name: '_l_false', modes: 'c', str: 'false', alias: 'false', keyword: true },
  {
    name: '_l_number', modes: 'c', recovery: false, re: [
      '0x[0-9a-fA-F]+',
      '0o[0-7]+',
      '0b[01]+',
      '[0-9]+(\\.([0-9]+(e[+-]?[0-9]+)?)?)?',
      '\\.?[0-9]+(e[+-]?[0-9]+)?',
    ].join('|'),
  },
  { name: '_l_dquote', modes: 'mc', str: '"', alias: '"' },
  { name: '_l_context', modes: 'c', str: 'context', alias: 'context', keyword: true },
  { name: '_l_dotdot', modes: 'c', recovery: false, str: '..', alias: '..' },
  { name: '_l_assign', modes: 'c', recovery: false, re: '=|\\+=|-=|\\*=|/=', alias: 'assign' },
  { name: '_l_arrow', modes: 'c', recovery: false, str: '=>', alias: '=>' },
  { name: '_l_or', modes: 'c', str: 'or', alias: 'or', keyword: true },
  { name: '_l_not', modes: 'c', str: 'not', alias: 'not', keyword: true },
  { name: '_l_and', modes: 'c', str: 'and', alias: 'and', keyword: true },
  { name: '_l_lt', modes: 'c', str: '<', alias: '<' },
  { name: '_l_gt', modes: 'c', str: '>', alias: '>' },
  { name: '_l_le', modes: 'c', recovery: false, str: '<=', alias: '<=' },
  { name: '_l_ge', modes: 'c', recovery: false, str: '>=', alias: '>=' },
  { name: '_l_eqeq', modes: 'c', recovery: false, str: '==', alias: '==' },
  { name: '_l_ne', modes: 'c', recovery: false, str: '!=', alias: '!=' },
  { name: '_l_in', modes: 'c', str: 'in', alias: 'in', keyword: true },
  { name: '_l_plus', modes: 'c', str: '+', alias: '+' },
  { name: '_l_minus', modes: 'c', str: '-', alias: '-' },
  { name: '_l_star', modes: 'c', str: '*', alias: '*' },
  { name: '_l_slash', modes: 'c', str: '/', alias: '/' },
  { name: '_l_dot', modes: 'c', str: '.', alias: '.' },
  { name: '_l_at', modes: 't', str: '@', alias: '@' },
  { name: '_l_lparen', modes: 'c', str: '(', alias: '(' },
  { name: '_l_rparen', modes: 'c', str: ')', alias: ')' },
  { name: '_l_lbrace', modes: 'c', str: '{', alias: '{' },
  { name: '_l_rbrace', modes: 'c', str: '}', alias: '}' },
  { name: '_l_if', modes: 'c', str: 'if', alias: 'if', keyword: true },
  { name: '_l_let', modes: 'c', str: 'let', alias: 'let', keyword: true },
  { name: '_l_let_eq', modes: 'c', variant: true, prec: 1, str: '=', alias: '=' },
  { name: '_l_set', modes: 'c', str: 'set', alias: 'set', keyword: true },
  { name: '_l_as', modes: 'c', str: 'as', alias: 'as', keyword: true },
  { name: '_l_import', modes: 'c', str: 'import', alias: 'import', keyword: true },
  { name: '_l_import_colon', modes: 'c', variant: true, prec: 10, str: ':', alias: ':' },
  { name: '_l_import_comma', modes: 'c', variant: true, prec: 1, str: ',', alias: ',' },
  { name: '_l_import_dot', modes: 'c', variant: true, prec: 2, str: '.', alias: '.' },
  { name: '_l_include', modes: 'c', str: 'include', alias: 'include', keyword: true },
  { name: '_l_for', modes: 'c', str: 'for', alias: 'for', keyword: true },
  { name: '_l_while', modes: 'c', str: 'while', alias: 'while', keyword: true },
  { name: '_l_show', modes: 'c', str: 'show', alias: 'show', keyword: true },
  { name: '_l_return', modes: 'c', str: 'return', alias: 'return', keyword: true },
  { name: '_l_break', modes: 'c', str: 'break', alias: 'break', keyword: true },
  { name: '_l_continue', modes: 'c', str: 'continue', alias: 'continue', keyword: true },
  { name: 'auto', modes: 'c', str: 'auto', keyword: true },
  { name: 'none', modes: 'c', str: 'none', keyword: true },
];

module.exports = { tokens, LB, SP, NOT_WS };

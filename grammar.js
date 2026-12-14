// abreviations:
//   LB  = line breack character
//   SP  = space only character
//   WS  = LB+SP
//
// The scanner (src/scanner.c) lexes every token: its own context-sensitive
// ones, and those of lexer/tokens.js, with the DFA that lexer/generate.js
// compiles them to (src/lexer.h).  All are external.

const { tokens } = require('./lexer/tokens.js');
const TOKENS = Object.fromEntries(tokens.map((t) => [t.name, t]));

// A token of lexer/tokens.js.
function T($, name) {
  if (!TOKENS[name]) throw new Error(`no token ${name} in lexer/tokens.js`);
  return $[name];
}

// The same, as it shows in trees.
function L($, name) {
  const t = TOKENS[name];
  return t.alias !== undefined ? alias(T($, name), t.alias) : T($, name);
}

// document as a whole, or what is inside content delimiter
function content($) {
  return seq(
    $._line_start_check,
    repeat(choice($._content_lb, $._line_content)),
  );
}

// content inside emph or strong delimiters
function inside($) {
  return repeat(choice($._content_lb, $._line_content));
}

module.exports = grammar({
  name: 'typst',
  extras: $ => [$.comment, $._sp, $._lb, $._hint],
  inline: $ => [$._pattern],
  externals: $ => [
    // The lexical tokens first, numbered as tree-sitter numbered them
    // when they were its own (error recovery prefers lower numbers).
    ...tokens.map((t) => $[t.name]),

    // identation
    $._indent,
    $._dedent,
    $._redent,

    // is at line start
    $._line_start_check,

    // delimited contexts
    $._token_content,
    $._token_strong,
    $._token_emph,
    $._barrier,
    $._token_bracket,
    $._token_section,
    $._termination,

    $._token_inlined_item_end,
    $._token_inlined_stmt_end,
    $._token_blocked_expr_end,
    $._token_math_letter,
    $._token_math_ident,
    $._token_math_frac,
    $._token_math_group_end,
    $._token_else,
    $._token_unit,
    $._token_url,
    $._token_item,
    $._token_term,
    $._token_head_1,
    $._token_head_2,
    $._token_head_3,
    $._token_head_4,
    $._token_head_5,
    $._token_head_p,
    $._token_string_blob,
    $._token_raw_span_blob,
    $._token_raw_blck_ldlm,
    $._token_raw_blck_rdlm,
    $._token_raw_blck_blob,
    $._token_raw_lang,
    $._token_label,
    $._token_anti_markup,

    $.comment,
    $._sp,

    // immediate
    $._immediate,
    $._immediate_paren,
    $._immediate_brack,
    $._immediate_ident,
    $._immediate_math_call,
    $._immediate_math_apply,
    $._immediate_math_field,
    $._immediate_math_prime,
    $._immediate_math_colon,
    $._token_label_open,
    $._token_shebang,
    $._nested_indent,

    $._recovery,
    // zero-width: "lex the next token without context" (see the scanner)
    $._hint,
  ],
  conflicts: $ => [
    [$._math_attach_sup, $._math_attach_sub],
  ],
  rules: {
    // Typst (0.13+) ignores a "#!" line at the very start of a file.
    // (From the scanner, before the zero-width line start check.)
    source_file: $ => seq(optional(alias($._token_shebang, $.shebang)), content($)),

    _line_content: $ => prec.right(choice(
      seq(choice($.section, $.item, $.term), repeat($._markup)),
      repeat1($._markup),
    )),

    escape: $ => seq(T($, '_l_escape'), $._immediate),
    url: $ => seq(T($, '_l_url_scheme'), $._token_url),

    // a line break in a content context
    _content_lb: $ => seq(optional($._redent), choice($.parbreak, $._lb), $._line_start_check),

    _brackets: $ => seq(alias($._token_bracket, $.text), content($), alias($._termination, $.text)),

    _markup: $ => choice(
      $.code,
      $.text,
      $._brackets,
      $.strong,
      $.emph,
      $.raw_blck,
      $.raw_span,
      $.math,
      $.url,
      $.label,
      $.ref,
      $.shorthand,
      $.quote,
      $.linebreak,
    ),

    text: $ => prec.right(repeat1(choice(
      $._token_anti_markup,
      $.escape,
      T($, '_l_text'),
    ))),

    _indented: $ => seq($._indent, inside($), $._dedent),
    // Since Typst 0.13 a heading may begin a list item ("- = A"), and so
    // may another item ("- - b"): the scanner then opens an indented
    // block at the inner marker's column, as if it began the next line,
    // so that later lines at that column stay in the outer item.
    item: $ => seq(
      alias($._token_item, '-'),
      choice(
        seq($._nested_indent, inside($), $._dedent),
        seq(
          $._barrier,
          $._line_start_check,
          optional($.heading),
          repeat($._markup),
          $._termination,
          optional($._indented),
        ),
      ),
    ),
    term: $ => seq(
      alias($._token_term, '/'),
      field('term', repeat($._markup)),
      L($, '_l_colon'),
      $._barrier,
      repeat($._markup),
      $._termination,
      optional($._indented)
    ),

    _section: $ => seq(
      $._token_section,
      inside($),
      $._termination,
    ),
    section: $ => seq(
      $.heading,
      alias($._section, $.content)
    ),
    heading: $ => seq(
      choice(
        alias($._token_head_1, '='),
        alias($._token_head_2, '=='),
        alias($._token_head_3, '==='),
        alias($._token_head_4, '===='),
        alias($._token_head_5, '====='),
        alias($._token_head_p, '======'),
      ),
      $._barrier,
      repeat($._markup),
      $._termination,
    ),
    strong: $ => seq(alias($._token_strong, '*'), inside($), alias($._termination, '*')),
    emph: $ => seq(alias($._token_emph, '_'), inside($), alias($._termination, '_')),
    raw_blck: $ => seq(
      alias($._token_raw_blck_ldlm, '```'),
      optional(field('lang', alias($._token_raw_lang, $.ident))),
      alias($._token_raw_blck_blob, $.blob),
      alias($._token_raw_blck_rdlm, '```'),
      $._immediate,
    ),
    raw_span: $ => seq(L($, '_l_backtick'), alias($._token_raw_span_blob, $.blob), L($, '_l_backtick'), $._immediate),

    math: $ => seq(L($, '_l_dollar'), optional($.formula), L($, '_l_dollar'), $._immediate),

    formula: $ => repeat1($._math_expr),
    _math_expr: $ => choice(
      $.code,
      alias($._math_group, $.group),
      alias($._token_math_letter, $.letter),
      alias(T($, '_l_math_number'), $.number),
      alias($._math_symbol, $.symbol),
      alias($._math_fac, $.fac),
      alias($._math_call, $.call),
      alias($._math_apply, $.apply),
      alias($._math_shorthand, $.shorthand),
      $._math_item,
      $.escape,
      $.string,
      $.linebreak,
      alias($._math_div, $.fraction),
      alias($._math_root, $.root),
      alias($._math_prime, $.prime),
      alias($._math_attach_sup, $.attach),
      alias($._math_attach_sub, $.attach),
      alias(T($, '_l_math_align'), $.align),
    ),

    _math_group: $ => prec(1, seq(
      L($, '_l_math_ldlm'),
      optional($.formula),
      alias($._token_math_group_end, ')')
    )),
    _math_item: $ => prec(8, choice(
      alias($._token_math_ident, $.ident),
      alias($._math_field, $.field),
    )),
    _math_div:    $ => prec.left(3, seq($._math_expr, alias($._token_math_frac, '/'), $._math_expr)),
    _math_root:   $ => prec.left(4, seq(T($, '_l_math_root'), $._math_expr)),
    _math_fac:    $ => prec.left(6, seq($._math_expr, L($, '_l_bang'))),
    _math_prime:  $ => prec.left(6, seq($._math_expr, $._immediate_math_prime)),
    _math_attach_sup: $ => prec.right(5, seq(
      $._math_expr,
      L($, '_l_caret'),
      field('sup', $._math_expr),
      optional(seq(L($, '_l_underscore'), field('sub', $._math_expr)))
    )),
    _math_attach_sub: $ => prec.right(5, seq(
      $._math_expr,
      L($, '_l_underscore'),
      field('sub', $._math_expr),
      optional(seq(L($, '_l_caret'), field('sup', $._math_expr)))
    )),
    _math_field: $ => prec.left(9, seq(
      $._math_item,
      $._immediate_math_field,
      field('field', alias($._token_math_ident, $.ident))
    )),
    // The arguments are a group, as in code: f(a, b) is
    // (call (ident) (group (formula) (formula))).
    _math_call: $ => prec(8, seq(
      field('item', $._math_item),
      $._immediate_math_call,
      alias($._math_args, $.group),
    )),
    _math_args: $ => prec(8, seq(
      L($, '_l_math_lpar'),
      repeat(seq(
        choice(alias($._math_tagged, $.tagged), optional($.formula)),
        choice(L($, '_l_comma'), L($, '_l_semi'))
      )),
      choice(alias($._math_tagged, $.tagged), optional($.formula)),
      L($, '_l_math_rpar'),
    )),
    _math_tag: $ =>prec(9, choice(
      alias($._token_math_ident, $.ident),
      alias($._token_math_letter, $.ident),
    )),
    // As in Typst, "name: value" is a named argument only when the
    // colon directly follows the name; "b : x" is math.
    _math_tagged: $ => prec(9, seq(
      field('field', $._math_tag),
      $._immediate_math_colon,
      L($, '_l_colon'),
      $.formula,
    )),
    _math_apply: $ => prec(7, seq(
      field('item', choice(
        alias($._token_math_letter, $.letter),
        alias($._math_shorthand, $.shorthand),
        $.escape,
        $.string,
        $._math_item,
      )),
      $._immediate_math_apply,
      alias($._math_group, $.group),
    )),
    _math_shorthand: $ => seq(T($, '_l_math_shorthand'), $._immediate),
    _math_symbol: $ => choice(
      L($, '_l_colon'),
      T($, '_l_math_orph'),
      T($, '_l_math_symbol'),
    ),

    code: $ => seq(L($, '_l_hash'), choice(
      seq($._item, alias($._token_inlined_item_end, 'end')),
      seq($._stmt, alias($._token_inlined_stmt_end, 'end')),
    )),

    _item: $ => prec(1, choice(
      $.auto,
      $.none,
      $.math,
      $.raw_span,
      $.raw_blck,
      $.flow,
      $.ident,
      $.label,
      $.bool,
      $.number,
      $.string,
      $.branch,
      // Loops end after their body, like branch (Typst: "A#for x in y {x}B")
      $.for,
      $.while,
      $.field,
      $.block,
      $.group,
      $.call,
      $.content,
      $.context,
    )),

    _stmt: $ => choice(
      $.let,
      $.set,
      $.import,
      $.include,
      $.show,
      $.return,
    ),

    _expr: $ => choice(
      $.auto,
      $.none,
      $.math,
      $.raw_span,
      $.raw_blck,
      $.flow,
      $.ident,
      $.label,
      $.bool,
      $.number,
      $.string,
      $.branch,
      $.field,
      $.block,
      $.group,
      $.call,
      $.content,
      $.context,
      $.elude,
      $.assign,
      $.lambda,
      $.not,
      $.or,
      $.and,
      $.cmp,
      $.in,
      $.add,
      $.sub,
      $.mul,
      $.div,
      $.sign,
      $.let,
      $.set,
      $.import,
      $.include,
      $.for,
      $.while,
      $.show,
      $.return,
      $.tagged,
    ),

    _pattern: $ => choice($.ident, $.group),
    ident:  $ => seq(T($, '_l_ident'), $._immediate),
    unit:   $ => $._token_unit,
    bool:   $ => choice(L($, '_l_true'), L($, '_l_false')),
    number: $ => prec.right(seq(
      T($, '_l_number'),
      $._immediate,
      optional(seq($.unit, $._immediate))
    )),
    string: $ => seq(L($, '_l_dquote'), repeat(choice($._token_string_blob, $.escape)), L($, '_l_dquote'), $._immediate),
    tagged: $ => prec.left(  1, seq(field('field', $._expr), L($, '_l_colon'), $._expr)),
    context:$ => prec.left(  2, seq(L($, '_l_context'), $._expr)),
    elude:  $ => prec.left(  3, seq(L($, '_l_dotdot'), optional($._expr))),
    assign: $ => prec.right( 4, seq(field('pattern', $._expr), L($, '_l_assign'), field('value', $._expr))),
    lambda: $ => prec.right( 5, seq(field('pattern', $._expr), L($, '_l_arrow'), field('value', $._expr))),
    or:     $ => prec.left(  6, seq($._expr, L($, '_l_or'), $._expr)),
    not:    $ => prec.left(  7, seq(L($, '_l_not'), $._expr)),
    and:    $ => prec.left(  7, seq($._expr, L($, '_l_and'), $._expr)),
    cmp:    $ => prec.left(  8, seq($._expr, choice(L($, '_l_lt'), L($, '_l_gt'), L($, '_l_le'), L($, '_l_ge'), L($, '_l_eqeq'), L($, '_l_ne')), $._expr)),
    in:     $ => prec.left(  9, seq($._expr, optional(L($, '_l_not')), L($, '_l_in'), $._expr)),
    add:    $ => prec.left( 10, seq($._expr, L($, '_l_plus'), $._expr)),
    sub:    $ => prec.left( 10, seq($._expr, L($, '_l_minus'), $._expr)),
    mul:    $ => prec.left( 11, seq($._expr, L($, '_l_star'), $._expr)),
    div:    $ => prec.left( 11, seq($._expr, L($, '_l_slash'), $._expr)),
    sign:   $ =>      prec( 12, seq(choice(L($, '_l_plus'), L($, '_l_minus')), $._expr)),
    call:   $ =>      prec( 13, seq(field('item', $._expr), choice( seq($._immediate_brack, $.content), seq($._immediate_paren, $.group) ))),
    field:  $ => prec(13, seq($._expr, L($, '_l_dot'), field('field', $.ident))),
    // "<" opens a label only when "<name>" is complete; otherwise, as in
    // Typst, it is text (in markup) or a comparison (in code).
    label: $ => seq(alias($._token_label_open, '<'), $._token_label, L($, '_l_gt')),
    ref: $ => seq(L($, '_l_at'), $._token_label, optional(seq($._immediate_brack, $.content))),
    content: $ => seq(
      alias($._token_content, '['),
      content($),
      alias($._termination, ']'),
      $._immediate,
    ),
    group: $ => seq(
      L($, '_l_lparen'),
      optional(L($, '_l_colon')),
      repeat(seq($._expr, L($, '_l_comma'))),
      optional($._expr),
      L($, '_l_rparen'),
      $._immediate,
    ),
    block: $ => seq(
      L($, '_l_lbrace'),
      repeat(seq($._expr, alias($._token_blocked_expr_end, 'sep'))),
      L($, '_l_rbrace'),
      $._immediate,
    ),
    branch: $ => prec.right(2, seq(
      L($, '_l_if'),
      field('condition', $._expr),
      choice($.block, $.content),
      repeat(choice($._sp, $.comment)),
      optional(seq(
        alias($._token_else, 'else'),
        choice($.block, $.content, $.branch)
      )),
    )),
    let: $ => prec.right(3, seq(
      L($, '_l_let'),
      field('pattern', $._expr),
      optional(seq(
        L($, '_l_let_eq'),
        field('value', $._expr)
      )),
    )),
    set: $ => prec.right(1, seq(
      L($, '_l_set'),
      $.call,
      optional(seq(
        L($, '_l_if'),
        field('condition', $._expr),
      )),
    )),
    as: $ => seq(L($, '_l_as'), $.ident),
    import: $ => prec.right(1, seq(
      L($, '_l_import'),
      field('import', $._expr),
      optional($.as),
      optional(seq(
        L($, '_l_import_colon'),
        choice(
          alias($._wildcard, $.wildcard),
          optional($._bindings),
          seq(L($, '_l_lparen'), optional($._bindings), L($, '_l_rparen')),
        ),
      )),
    )),
    // A rule, so that the token itself is named "*" (in ERROR nodes).
    _wildcard: $ => L($, '_l_star'),
    _bindings: $ => seq(
      $.binding,
      repeat(seq(L($, '_l_import_comma'), $.binding)),
      optional(L($, '_l_import_comma')),
    ),
    binding: $ => prec.right(seq($.ident, repeat(seq(L($, '_l_import_dot'), $.ident)), optional($.as))),
    include: $ => prec(0, seq(
      L($, '_l_include'),
      $._expr,
    )),
    for: $ => seq(
      L($, '_l_for'),
      field('pattern', $._pattern),
      L($, '_l_in'),
      field('value', $._expr),
      choice($.block, $.content),
    ),
    while: $ => seq(
      L($, '_l_while'),
      field('condition', $._expr),
      choice($.block, $.content),
    ),
    show: $ => seq(
      L($, '_l_show'),
      optional(field('pattern', $._expr)),
      L($, '_l_import_colon'),
      field('value', $._expr),
    ),
    return: $ => prec.right(seq(L($, '_l_return'), optional($._expr))),
    flow: $ => choice(L($, '_l_break'), L($, '_l_continue')),
  },
});


#!/usr/bin/env node
// Compile the tokens of lexer/tokens.js to a DFA, written as C tables and
// a small runtime to src/lexer.h, which src/scanner.c includes.
//
//   node lexer/generate.js
//
// This is a regular (type 3) grammar compiler: each token's pattern is
// parsed, turned into an NFA (Thompson's construction), and the NFA of
// all tokens into one DFA (subset construction).  A DFA state keeps the
// tokens its NFA states belong to, so the scanner can lex with only the
// tokens valid in the current parse state, and resolve conflicts the way
// tree-sitter's own lexer does (see tokens.js).
//
// Pattern syntax: literal characters, `.` (anything but "\n"), classes
// `[...]` and `[^...]` with ranges, groups `(...)`, `|`, `?`, `*`, `+`,
// and the escapes \n \r \t \v \f \xHH \uHHHH \p{XID_Start}
// \p{XID_Continue}, and a backslash before any other character for the
// character itself.

'use strict';
const fs = require('fs');
const path = require('path');
const { tokens } = require('./tokens.js');

const ROOT = path.join(__dirname, '..');
const MAX_CHAR = 0x10ffff;

// Character sets: sorted lists of disjoint [lo, hi] ranges. /////////////

function normalize(ranges) {
  const sorted = ranges.slice().sort((a, b) => a[0] - b[0]);
  const out = [];
  for (const [lo, hi] of sorted) {
    const last = out[out.length - 1];
    if (last && lo <= last[1] + 1) last[1] = Math.max(last[1], hi);
    else out.push([lo, hi]);
  }
  return out;
}
function negate(set) {
  const out = [];
  let next = 0;
  for (const [lo, hi] of set) {
    if (lo > next) out.push([next, lo - 1]);
    next = hi + 1;
  }
  if (next <= MAX_CHAR) out.push([next, MAX_CHAR]);
  return out;
}
function contains(set, c) {
  let lo = 0, hi = set.length - 1;
  while (lo <= hi) {
    const mid = (lo + hi) >> 1;
    if (c < set[mid][0]) hi = mid - 1;
    else if (c > set[mid][1]) lo = mid + 1;
    else return true;
  }
  return false;
}

// The Unicode classes, from the tables the scanner uses too.
function unicodeTable(name) {
  const text = fs.readFileSync(path.join(ROOT, 'src', 'unicode.h'), 'utf8');
  const start = text.indexOf(`ucd_table_${name}[`);
  if (start < 0) throw new Error(`no table ${name} in src/unicode.h`);
  const body = text.slice(start, text.indexOf('};', start));
  const out = [];
  for (const m of body.matchAll(/\{(0x[0-9a-fA-F]+),\s*(0x[0-9a-fA-F]+)\}/g)) {
    out.push([parseInt(m[1], 16), parseInt(m[2], 16)]);
  }
  return normalize(out);
}
const CLASSES = {
  XID_Start: unicodeTable('xid_start'),
  XID_Continue: unicodeTable('xid_continue'),
};

// Patterns. ////////////////////////////////////////////////////////////

// A pattern parses to a tree of
//   { type: 'set', set }, { type: 'seq', items }, { type: 'alt', items },
//   { type: 'rep', item, min, max } (max Infinity or 1)
function parsePattern(source) {
  const chars = Array.from(source);
  let i = 0;
  const fail = (msg) => {
    throw new Error(`pattern ${JSON.stringify(source)} at ${i}: ${msg}`);
  };
  const peek = () => chars[i];
  const eat = (c) => (chars[i] === c ? (i++, true) : false);

  function hex(n) {
    const digits = chars.slice(i, i + n).join('');
    if (!/^[0-9a-fA-F]+$/.test(digits) || digits.length !== n) fail('bad hex escape');
    i += n;
    return parseInt(digits, 16);
  }
  // An escape after the backslash: a set.
  function escape() {
    const c = chars[i++];
    if (c === undefined) fail('trailing backslash');
    switch (c) {
      case 'n': return [[10, 10]];
      case 'r': return [[13, 13]];
      case 't': return [[9, 9]];
      case 'v': return [[11, 11]];
      case 'f': return [[12, 12]];
      case 'x': { const v = hex(2); return [[v, v]]; }
      case 'u': {
        if (peek() === '{') return [[0x75, 0x75]];  // "\u{" is "u", "{"
        const v = hex(4); return [[v, v]];
      }
      case 'p': {
        if (!eat('{')) fail('expected { after \\p');
        let name = '';
        while (peek() !== '}') {
          if (peek() === undefined) fail('unterminated \\p{');
          name += chars[i++];
        }
        i++;
        if (!CLASSES[name]) fail(`unknown class ${name}`);
        return CLASSES[name];
      }
      default: {
        const v = c.codePointAt(0);
        return [[v, v]];
      }
    }
  }
  function classItem() {
    if (eat('\\')) return escape();
    const c = chars[i++];
    if (c === undefined) fail('unterminated class');
    return [[c.codePointAt(0), c.codePointAt(0)]];
  }
  function charClass() {
    const negated = eat('^');
    let ranges = [];
    while (!eat(']')) {
      const first = classItem();
      if (peek() === '-' && chars[i + 1] !== ']' && chars[i + 1] !== undefined) {
        i++;
        const last = classItem();
        if (first.length !== 1 || last.length !== 1 || first[0][0] !== first[0][1]) fail('bad range');
        ranges.push([first[0][0], last[0][0]]);
      } else {
        ranges = ranges.concat(first);
      }
    }
    const set = normalize(ranges);
    return negated ? negate(set) : set;
  }
  function atom() {
    const c = chars[i++];
    switch (c) {
      case '(': {
        const inner = alt();
        if (!eat(')')) fail('expected )');
        return inner;
      }
      case '[': return { type: 'set', set: charClass() };
      case '.': return { type: 'set', set: negate([[10, 10]]) };
      case '\\': return { type: 'set', set: escape() };
      default: return { type: 'set', set: [[c.codePointAt(0), c.codePointAt(0)]] };
    }
  }
  function seq() {
    const items = [];
    while (i < chars.length && peek() !== '|' && peek() !== ')') {
      let item = atom();
      for (;;) {
        if (eat('*')) item = { type: 'rep', item, min: 0, max: Infinity };
        else if (eat('+')) item = { type: 'rep', item, min: 1, max: Infinity };
        else if (eat('?')) item = { type: 'rep', item, min: 0, max: 1 };
        else break;
      }
      items.push(item);
    }
    return { type: 'seq', items };
  }
  function alt() {
    const items = [seq()];
    while (eat('|')) items.push(seq());
    return items.length === 1 ? items[0] : { type: 'alt', items };
  }
  const tree = alt();
  if (i !== chars.length) fail('unexpected )');
  return tree;
}

function literal(str) {
  return {
    type: 'seq',
    items: Array.from(str).map((c) => ({ type: 'set', set: [[c.codePointAt(0), c.codePointAt(0)]] })),
  };
}

// NFA. /////////////////////////////////////////////////////////////////
//
// States: { eps: [ids] } | { set, next, token } | { accept: token }

const nfa = [];
function newState(state) {
  nfa.push(state);
  return nfa.length - 1;
}
// Build `node` so that it continues to `next`; return its start state.
function build(node, next, token) {
  switch (node.type) {
    case 'set':
      return newState({ set: node.set, next, token });
    case 'seq': {
      let start = next;
      for (let k = node.items.length - 1; k >= 0; k--) start = build(node.items[k], start, token);
      return start;
    }
    case 'alt':
      return newState({ eps: node.items.map((item) => build(item, next, token)) });
    case 'rep': {
      if (node.max === 1) {
        return newState({ eps: [build(node.item, next, token), next] });
      }
      // item* : loop -> (item -> loop | next); item+ : item -> loop
      const loop = newState({ eps: [] });
      const body = build(node.item, loop, token);
      nfa[loop].eps = [body, next];
      return node.min === 0 ? loop : body;
    }
  }
  throw new Error(`bad node ${node.type}`);
}

const starts = [];
tokens.forEach((tok, index) => {
  if (tok.keyword) return;  // lexed as identifiers, see the scanner
  const tree = tok.str !== undefined ? literal(tok.str) : parsePattern(tok.re);
  const accept = newState({ accept: index });
  starts.push(build(tree, accept, index));
});

function closure(ids) {
  const seen = new Set();
  const stack = [...ids];
  while (stack.length) {
    const id = stack.pop();
    if (seen.has(id)) continue;
    seen.add(id);
    if (nfa[id].eps) stack.push(...nfa[id].eps);
  }
  return [...seen].sort((a, b) => a - b);
}

// DFA. /////////////////////////////////////////////////////////////////

const prec = (index) => tokens[index].prec || 0;
const dfa = [];
const byKey = new Map();
function dfaState(ids) {
  const key = ids.join(',');
  if (byKey.has(key)) return byKey.get(key);
  const index = dfa.length;
  byKey.set(key, index);
  dfa.push({ ids, completions: [], transitions: [] });
  return index;
}

dfaState(closure(starts));
for (let s = 0; s < dfa.length; s++) {
  const state = dfa[s];
  for (const id of state.ids) {
    if (nfa[id].accept !== undefined) state.completions.push(nfa[id].accept);
  }
  state.completions.sort((a, b) => a - b);

  const advances = state.ids.filter((id) => nfa[id].set);
  // Split the alphabet at every range boundary, then group the pieces by
  // the NFA states that move on them.
  const bounds = new Set();
  for (const id of advances) {
    for (const [lo, hi] of nfa[id].set) { bounds.add(lo); bounds.add(hi + 1); }
  }
  const points = [...bounds].sort((a, b) => a - b);
  const groups = new Map();
  for (let k = 0; k + 1 < points.length; k++) {
    const lo = points[k], hi = points[k + 1] - 1;
    const movers = advances.filter((id) => contains(nfa[id].set, lo));
    if (!movers.length) continue;
    const key = movers.join(',');
    if (!groups.has(key)) groups.set(key, { movers, ranges: [] });
    groups.get(key).ranges.push([lo, hi]);
  }
  for (const { movers, ranges } of groups.values()) {
    const target = dfaState(closure(movers.map((id) => nfa[id].next)));
    // The tokens that move, each with its precedence.
    const moves = [...new Set(movers.map((id) => nfa[id].token))].sort((a, b) => a - b);
    state.transitions.push({ ranges: normalize(ranges), target, moves });
  }
}

// Output. //////////////////////////////////////////////////////////////

const cname = (tok) => 'LEX_' + tok.name.replace(/^_+/, '').replace(/^l_/, '').toUpperCase();
const out = [];
out.push('// Generated by lexer/generate.js from lexer/tokens.js: do not edit.');
out.push('#ifndef TYPST_LEXER_H');
out.push('#define TYPST_LEXER_H');
out.push('#include <stdbool.h>');
out.push('#include <stdint.h>');
out.push('');
out.push('// The lexical tokens, in the order of lexer/tokens.js (and of the');
out.push('// external tokens in grammar.js, after the scanner\'s own).');
out.push('enum lex_token {');
tokens.forEach((tok) => out.push(`\t${cname(tok)},`));
out.push('\tLEX_COUNT,');
out.push('};');
out.push('');
out.push('// Explicit precedence, and implicit: 2 for a string, 0 for a pattern.');
out.push(`static const int8_t lex_prec[LEX_COUNT] = {${tokens.map((t) => t.prec || 0).join(', ')}};`);
out.push(`static const int8_t lex_implicit[LEX_COUNT] = {${tokens.map((t) => (t.str !== undefined ? 2 : 0)).join(', ')}};`);
out.push('// Whether the token is lexed after a syntax error.');
out.push(`static const bool lex_recovery[LEX_COUNT] = {${tokens.map((t) => (t.recovery === false ? 'false' : 'true')).join(', ')}};`);
out.push('// The modes of the token: 1 markup, 2 math, 4 code.');
out.push(`static const uint8_t lex_modes[LEX_COUNT] = {${tokens.map((t) => (t.modes.includes('t') ? 1 : 0) | (t.modes.includes('m') ? 2 : 0) | (t.modes.includes('c') ? 4 : 0)).join(', ')}};`);
out.push('// Whether the token is a special-purpose twin of a general one.');
out.push(`static const bool lex_variant[LEX_COUNT] = {${tokens.map((t) => (t.variant ? 'true' : 'false')).join(', ')}};`);
out.push(`#define LEX_WORD ${cname(tokens.find((t) => t.word))}`);
out.push('');
out.push('// Keywords: lexed as the word token, then looked up here.');
out.push('static const struct { const char *text; uint16_t token; } lex_keywords[] = {');
tokens.forEach((tok) => {
  if (tok.keyword) out.push(`\t{"${tok.str}", ${cname(tok)}},`);
});
out.push('};');
out.push(`#define LEX_KEYWORD_COUNT ${tokens.filter((t) => t.keyword).length}`);
out.push(`#define LEX_KEYWORD_MAX ${Math.max(...tokens.filter((t) => t.keyword).map((t) => t.str.length))}`);
out.push('');

// Tables: per state, completions and transitions; per transition, the
// tokens that move and its ranges.
const comps = [], compStart = [];
const trans = [], transStart = [];
const moves = [];
const ranges = [];
for (const state of dfa) {
  compStart.push(comps.length);
  comps.push(...state.completions);
  transStart.push(trans.length);
  for (const t of state.transitions) {
    trans.push({ target: t.target, moveStart: moves.length, moveEnd: moves.length + t.moves.length, rangeStart: ranges.length, rangeEnd: ranges.length + t.ranges.length });
    moves.push(...t.moves);
    ranges.push(...t.ranges);
  }
}
compStart.push(comps.length);
transStart.push(trans.length);

const wrap = (items, per = 12) => {
  const lines = [];
  for (let k = 0; k < items.length; k += per) lines.push('\t' + items.slice(k, k + per).join(', ') + ',');
  return lines.join('\n');
};
out.push(`#define LEX_STATE_COUNT ${dfa.length}`);
out.push(`static const uint16_t lex_comp_start[${compStart.length}] = {\n${wrap(compStart)}\n};`);
out.push(`static const uint8_t lex_comps[${Math.max(comps.length, 1)}] = {\n${wrap(comps.length ? comps : [0])}\n};`);
out.push(`static const uint16_t lex_trans_start[${transStart.length}] = {\n${wrap(transStart)}\n};`);
out.push('struct lex_transition { uint16_t target, move_start, move_end, range_start, range_end; };');
out.push(`static const struct lex_transition lex_trans[${trans.length}] = {\n${wrap(trans.map((t) => `{${t.target}, ${t.moveStart}, ${t.moveEnd}, ${t.rangeStart}, ${t.rangeEnd}}`), 4)}\n};`);
out.push(`static const uint8_t lex_moves[${moves.length}] = {\n${wrap(moves)}\n};`);
out.push('struct lex_range { int32_t lo, hi; };');
out.push(`static const struct lex_range lex_ranges[${ranges.length}] = {\n${wrap(ranges.map(([lo, hi]) => `{0x${lo.toString(16)}, 0x${hi.toString(16)}}`), 6)}\n};`);
out.push('');
out.push(fs.readFileSync(path.join(__dirname, 'runtime.h'), 'utf8').trimEnd());
out.push('');
out.push('#endif');
out.push('');

fs.writeFileSync(path.join(ROOT, 'src', 'lexer.h'), out.join('\n'));
console.log(`src/lexer.h: ${tokens.length} tokens, ${nfa.length} NFA states, ${dfa.length} DFA states, ${trans.length} transitions, ${ranges.length} ranges`);

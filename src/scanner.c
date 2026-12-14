// The Typst scanner: it lexes every token of the grammar.
//
// A call first tries the context-sensitive tokens (scan_context): those
// that depend on the scanner's state, such as the containers of markup
// (strong, emph, content, headings, items), indentation, line starts and
// "immediate" tokens, which must directly follow the previous token.
// Then the tokens of lexer/tokens.js (scan_lexical), with the DFA that
// lexer/generate.js compiles them to (lexer.h).  See DOC.md.

#include "tree_sitter/parser.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "unicode.h"
#include "lexer.h"

// The external tokens of grammar.js, after those of lexer/tokens.js
// (enum lex_token), which come first.
enum token_type {
	TOKEN_INDENT = LEX_COUNT,
	TOKEN_DEDENT,
	TOKEN_REDENT,

	TOKEN_LINE_START_CHECK,

	TOKEN_CONTENT,
	TOKEN_STRONG,
	TOKEN_EMPH,
	TOKEN_BARRIER,
	TOKEN_BRACKET,
	TOKEN_SECTION,
	TOKEN_TERMINATION,

	TOKEN_INLINED_ITEM_END,
	TOKEN_INLINED_STMT_END,
	TOKEN_BLOCKED_EXPR_END,
	TOKEN_MATH_LETTER,
	TOKEN_MATH_IDENT,
	TOKEN_MATH_FRAC,
	TOKEN_MATH_GROUP_END,
	TOKEN_ELSE,
	TOKEN_UNIT,
	TOKEN_URL,
	TOKEN_ITEM,
	TOKEN_TERM,
	TOKEN_HEAD_1,
	TOKEN_HEAD_2,
	TOKEN_HEAD_3,
	TOKEN_HEAD_4,
	TOKEN_HEAD_5,
	TOKEN_HEAD_P,
	TOKEN_STRING_BLOB,
	TOKEN_RAW_SPAN_BLOB,
	TOKEN_RAW_BLCK_LDLM,
	TOKEN_RAW_BLCK_RDLM,
	TOKEN_RAW_BLCK_BLOB,
	TOKEN_RAW_LANG,
	TOKEN_LABEL,
	TOKEN_ANTI_MARKUP,

	TOKEN_COMMENT,
	TOKEN_SPACE,

	TOKEN_IMMEDIATE_SET,
	TOKEN_IMMEDIATE_PAREN,
	TOKEN_IMMEDIATE_BRACK,
	TOKEN_IMMEDIATE_IDENT,
	TOKEN_IMMEDIATE_MATH_CALL,
	TOKEN_IMMEDIATE_MATH_APPLY,
	TOKEN_IMMEDIATE_MATH_FIELD,
	TOKEN_IMMEDIATE_MATH_PRIME,
	TOKEN_IMMEDIATE_MATH_COLON,
	TOKEN_LABEL_OPEN,
	TOKEN_SHEBANG,
	TOKEN_NESTED_INDENT,

	// valid only after a syntax error, when every token is
	TOKEN_RECOVERY,
	// zero-width: "lex the next token without context" (see the end)
	TOKEN_HINT,
};

// Character classes. //////////////////////////////////////////////////

static bool is_sp(int32_t c) {
	return (
		c == ' ' ||
		c == '\t' ||
		c == 0x1680 ||
		(c >= 0x2000 && c <= 0x200a) ||
		c == 0x202f ||
		c == 0x205f ||
		c == 0x3000
	);
}
static bool is_lb(int32_t c) {
	return (
		c == '\n' ||
		c == '\r' ||
		c == '\v' ||
		c == '\f' ||
		c == 0x85 ||
		c == 0x2028 ||
		c == 0x2029
	);
}

static bool unicode_class(const struct unicode_range t[], size_t len, int32_t c) {
	size_t min = 0, max = len;
	while (max - min > 1) {
		size_t mid = (min + max) / 2;
		if ((uint32_t)c < t[mid].min) max = mid;
		else min = mid;
	}
	return t[min].min <= (uint32_t)c && (uint32_t)c <= t[min].max;
}
static bool is_id_start(int32_t c) {
	return unicode_class(ucd_table_xid_start, UCD_LEN_XID_START, c);
}
static bool is_id_continue(int32_t c) {
	return unicode_class(ucd_table_xid_continue, UCD_LEN_XID_CONTINUE, c);
}
// alphanumeric except Han, Hiragana, Katakana and Hangul
static bool is_word_part(int32_t c) {
	return unicode_class(ucd_table_in_word, UCD_LEN_IN_WORD, c);
}
// in a label: "<name>" or "@name"
static bool is_label_part(int32_t c) {
	return is_id_continue(c) || c == '-' || c == '.' || c == ':';
}

// A growable stack of u32. /////////////////////////////////////////////

struct stack {
	uint32_t len;
	uint32_t cap;
	uint32_t *items;
};

static void stack_push(struct stack *self, uint32_t value) {
	if (self->len == self->cap) {
		self->cap = self->cap ? self->cap * 2 : 8;
		self->items = realloc(self->items, sizeof *self->items * self->cap);
	}
	self->items[self->len++] = value;
}
static void stack_pop(struct stack *self) {
	if (self->len > 0) self->len--;
}
static uint32_t *stack_top(struct stack *self) {
	return &self->items[self->len - 1];
}
static unsigned stack_serialize(const struct stack *self, char *buffer) {
	memcpy(buffer, &self->len, sizeof self->len);
	if (self->len > 0) memcpy(buffer + sizeof self->len, self->items, sizeof *self->items * self->len);
	return sizeof self->len + sizeof *self->items * self->len;
}
static unsigned stack_deserialize(struct stack *self, const char *buffer) {
	uint32_t len;
	memcpy(&len, buffer, sizeof len);
	self->len = 0;
	while (self->cap < len) {
		self->cap = self->cap ? self->cap * 2 : 8;
		self->items = realloc(self->items, sizeof *self->items * self->cap);
	}
	if (len > 0) memcpy(self->items, buffer + sizeof len, sizeof *self->items * len);
	self->len = len;
	return sizeof len + sizeof *self->items * len;
}

// The scanner. /////////////////////////////////////////////////////////

// The markup constructs the scanner is inside, innermost last.
enum container {
	CONTAINER_CONTENT,  // [...] of code
	CONTAINER_STRONG,   // *...*
	CONTAINER_EMPH,     // _..._
	CONTAINER_BARRIER,  // the line of a heading, item or term
	CONTAINER_BRACKET,  // [...] in markup, which is text
	// The content of a heading of level n is CONTAINER_SECTION + n.
	CONTAINER_SECTION,
};

// How a container ends at the current character.
enum termination {
	TERMINATION_NONE,       // it does not
	TERMINATION_INCLUSIVE,  // with this character, its closing delimiter
	TERMINATION_EXCLUSIVE,  // before this character
};

#define SCAN_BUF 64

struct scanner {
	// The indentation columns of the nested blocks (lists, terms).
	struct stack indentation;
	// The containers (enum container).
	struct stack containers;
	// For URLs: the brackets and parentheses still open.  Used within a
	// token only.
	struct stack delimiters;
	// Whether the last token was not trivia (space or comment): tokens
	// that must directly follow it are valid ("immediate").
	bool immediate;
	// The level of the last heading.
	uint8_t heading_level;
	// Whether a heading, item or term marker may start here.
	bool line_start;
	// The number of backticks that opened the raw block.
	uint8_t raw_level;
	// The next token is lexed by the DFA alone, without the context scan.
	bool lexical_only;

	// Within a call only: the characters consumed since the start of the
	// token, and how many of them its end was marked after.
	int32_t buf[SCAN_BUF];
	unsigned n;
	unsigned marked;
};

#define next (lexer->lookahead)

static void adv(struct scanner *self, TSLexer *lexer) {
	if (self->n < SCAN_BUF) self->buf[self->n] = next;
	self->n++;
	lexer->advance(lexer, false);
}
static void mark(struct scanner *self, TSLexer *lexer) {
	lexer->mark_end(lexer);
	self->marked = self->n;
}

// What a scan function found.
enum scan {
	SCAN_NEXT,   // none of its tokens: try the next function
	SCAN_TOKEN,  // a token, in lexer->result_symbol
	SCAN_NONE,   // no context token here: lex with the DFA
};

// Accept the token, ending here.
static enum scan accept(struct scanner *self, TSLexer *lexer, int symbol) {
	lexer->result_symbol = symbol;
	mark(self, lexer);
	return SCAN_TOKEN;
}
// Accept the token, ending where it was last marked (zero-width when
// nothing was marked since the start).
static enum scan accept_marked(TSLexer *lexer, int symbol) {
	lexer->result_symbol = symbol;
	return SCAN_TOKEN;
}

// Containers and indentation. //////////////////////////////////////////

static void indent(struct scanner *self, uint32_t column) {
	stack_push(&self->indentation, column);
}
static void dedent(struct scanner *self) {
	stack_pop(&self->indentation);
}
static void redent(struct scanner *self, uint32_t column) {
	if (self->indentation.len > 0) *stack_top(&self->indentation) = column;
}
static uint32_t container_at(struct scanner *self, uint32_t depth) {
	return self->containers.items[self->containers.len - 1 - depth];
}

// How the container `depth' levels up from the innermost ends here.
static enum termination termination(struct scanner *self, TSLexer *lexer, uint32_t depth) {
	if (self->containers.len == depth) {
		return lexer->eof(lexer) ? TERMINATION_EXCLUSIVE : TERMINATION_NONE;
	}
	uint32_t container = container_at(self, depth);
	// "]" ends all but brackets and content, which it closes.
	if (container != CONTAINER_BRACKET && container != CONTAINER_CONTENT && next == ']') {
		return TERMINATION_EXCLUSIVE;
	}
	switch (container) {
		case CONTAINER_BRACKET:
			if (lexer->eof(lexer)) return TERMINATION_EXCLUSIVE;
			if (next == ']') return TERMINATION_INCLUSIVE;
			if (self->containers.len > 1 && termination(self, lexer, depth + 1) != TERMINATION_NONE) {
				return TERMINATION_EXCLUSIVE;
			}
			return TERMINATION_NONE;

		case CONTAINER_CONTENT:
			return next == ']' ? TERMINATION_INCLUSIVE : TERMINATION_NONE;

		case CONTAINER_STRONG:
			return next == '*' ? TERMINATION_INCLUSIVE : TERMINATION_NONE;

		case CONTAINER_EMPH:
			return next == '_' ? TERMINATION_INCLUSIVE : TERMINATION_NONE;

		case CONTAINER_BARRIER:
			if (is_lb(next) || lexer->eof(lexer)) return TERMINATION_EXCLUSIVE;
			// Inside strong or emph, the line does not end the barrier.
			return TERMINATION_NONE;

		default:  // a section
			if (self->containers.len > 1 && termination(self, lexer, depth + 1) != TERMINATION_NONE) {
				return TERMINATION_EXCLUSIVE;
			}
			if (lexer->eof(lexer)) return TERMINATION_EXCLUSIVE;
			return TERMINATION_NONE;
	}
}

// Trivia. //////////////////////////////////////////////////////////////

// A comment, at a "/".  The "/" is consumed even when no comment
// follows.
static bool scan_comment(struct scanner *self, TSLexer *lexer) {
	if (next != '/') return false;
	adv(self, lexer);
	if (next == '/') {
		while (!lexer->eof(lexer) && !is_lb(next)) adv(self, lexer);
	}
	else if (next == '*') {
		adv(self, lexer);
		unsigned level = 0;
		while (!lexer->eof(lexer)) {
			if (next == '*') {
				adv(self, lexer);
				if (next == '/') {
					adv(self, lexer);
					if (level == 0) break;
					level--;
				}
			}
			else if (next == '/') {
				adv(self, lexer);
				if (next == '*') {
					adv(self, lexer);
					level++;
				}
			}
			else {
				adv(self, lexer);
			}
		}
	}
	else {
		return false;
	}
	self->immediate = false;
	accept(self, lexer, TOKEN_COMMENT);
	return true;
}

// Skip a comment at a "/", only looking ahead; false when the "/" starts
// none (it is consumed).
static bool skip_comment(struct scanner *self, TSLexer *lexer) {
	adv(self, lexer);
	if (next == '/') {
		while (!lexer->eof(lexer) && !is_lb(next)) adv(self, lexer);
		return true;
	}
	if (next == '*') {
		adv(self, lexer);
		unsigned level = 0;
		while (!lexer->eof(lexer)) {
			if (next == '*') {
				adv(self, lexer);
				if (next == '/') {
					adv(self, lexer);
					if (level == 0) break;
					level--;
				}
			}
			else if (next == '/') {
				adv(self, lexer);
				if (next == '*') {
					adv(self, lexer);
					level++;
				}
			}
			else {
				adv(self, lexer);
			}
		}
		return true;
	}
	return false;
}

static bool scan_space(struct scanner *self, TSLexer *lexer) {
	if (!is_sp(next)) return false;
	while (is_sp(next)) adv(self, lexer);
	self->immediate = false;
	accept(self, lexer, TOKEN_SPACE);
	return true;
}

// Whether the text from here is "else" as a keyword (not the start of
// a longer identifier); consumes what matches.
static bool eat_else(struct scanner *self, TSLexer *lexer) {
	const char *word = "else";
	for (const char *c = word; *c; c++) {
		if (next != *c) return false;
		adv(self, lexer);
	}
	return true;
}

// Scan functions, in the order they are tried. /////////////////////////

// "#!..." as the first line of a file.  Valid only there, with the
// line start check that the file begins with: when "#" starts code,
// that zero-width token instead.
static enum scan scan_shebang(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!valid[TOKEN_SHEBANG] || next != '#') return SCAN_NEXT;
	adv(self, lexer);
	if (next == '!') {
		while (!lexer->eof(lexer) && !is_lb(next)) adv(self, lexer);
		return accept(self, lexer, TOKEN_SHEBANG);
	}
	if (valid[TOKEN_LINE_START_CHECK]) return accept_marked(lexer, TOKEN_LINE_START_CHECK);
	return SCAN_NONE;
}

// After a token that may be followed by an immediate one: sets the flag
// that trivia clear.  Before trivia, then.
static enum scan scan_immediate_set(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!valid[TOKEN_IMMEDIATE_SET]) return SCAN_NEXT;
	self->immediate = true;
	return accept_marked(lexer, TOKEN_IMMEDIATE_SET);
}

// Labels: "<" only when a complete "<name>" follows, and the name of a
// label or reference (which does not end with "." or ":").
static enum scan scan_label(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (valid[TOKEN_LABEL_OPEN] && next == '<') {
		adv(self, lexer);
		mark(self, lexer);
		if (!is_id_continue(next) && next != '-') return SCAN_NONE;
		while (is_label_part(next)) adv(self, lexer);
		if (next != '>') return SCAN_NONE;
		return accept_marked(lexer, TOKEN_LABEL_OPEN);
	}
	if (valid[TOKEN_LABEL] && (is_id_continue(next) || next == '-')) {
		adv(self, lexer);
		mark(self, lexer);
		while (is_label_part(next)) {
			bool end = next != '.' && next != ':';
			adv(self, lexer);
			if (end) mark(self, lexer);
		}
		self->immediate = true;
		return accept_marked(lexer, TOKEN_LABEL);
	}
	return SCAN_NEXT;
}

// Raw text: `...` and ```lang ...```.
static enum scan scan_raw(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (valid[TOKEN_RAW_SPAN_BLOB]) {
		while (next != '`' && !lexer->eof(lexer)) adv(self, lexer);
		return accept(self, lexer, TOKEN_RAW_SPAN_BLOB);
	}
	if (valid[TOKEN_RAW_LANG] && (next == '_' || is_id_start(next))) {
		adv(self, lexer);
		while (next == '-' || is_id_continue(next)) adv(self, lexer);
		return accept(self, lexer, TOKEN_RAW_LANG);
	}
	if (valid[TOKEN_RAW_BLCK_LDLM] && next == '`') {
		uint8_t level = 0;
		while (next == '`') {
			adv(self, lexer);
			level++;
			// Two backticks are an empty raw span.
			if (level == 2 && next != '`') return SCAN_NONE;
		}
		if (level < 3) return SCAN_NONE;
		self->raw_level = level;
		return accept(self, lexer, TOKEN_RAW_BLCK_LDLM);
	}
	if (valid[TOKEN_RAW_BLCK_BLOB]) {
		// Up to the closing backticks, as many as opened.
		while (!lexer->eof(lexer)) {
			uint8_t level = 0;
			while (next == '`') {
				adv(self, lexer);
				level++;
				if (level == self->raw_level) return accept_marked(lexer, TOKEN_RAW_BLCK_BLOB);
			}
			adv(self, lexer);
			mark(self, lexer);
		}
		return SCAN_NONE;
	}
	if (valid[TOKEN_RAW_BLCK_RDLM]) {
		for (uint8_t level = 0; level < self->raw_level; level++) {
			if (next != '`') return SCAN_NONE;
			adv(self, lexer);
		}
		self->raw_level = 0;
		return accept(self, lexer, TOKEN_RAW_BLCK_RDLM);
	}
	return SCAN_NEXT;
}

// The rest of a URL after "http://": its characters, with brackets and
// parentheses only when balanced.
static enum scan scan_url(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!valid[TOKEN_URL]) return SCAN_NEXT;
	enum { BRACK, PAREN };
	self->delimiters.len = 0;
	for (;; adv(self, lexer)) {
		int32_t c = next;
		uint32_t *open = self->delimiters.len ? stack_top(&self->delimiters) : NULL;
		if (
			(c >= 'a' && c <= 'z') ||
			(c >= 'A' && c <= 'Z') ||
			(c >= '0' && c <= '9') ||
			(c > 0 && c < 128 && strchr("!#$%&*+,-./:;=?@_~'", c))
		) {
			continue;
		}
		if (c == '[') stack_push(&self->delimiters, BRACK);
		else if (c == '(') stack_push(&self->delimiters, PAREN);
		else if (c == ']' && open && *open == BRACK) stack_pop(&self->delimiters);
		else if (c == ')' && open && *open == PAREN) stack_pop(&self->delimiters);
		else return accept(self, lexer, TOKEN_URL);
	}
}

// The end of a container: strong, emph, content, or the line or content
// of a heading, item or term.
static enum scan scan_termination(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!valid[TOKEN_TERMINATION]) return SCAN_NEXT;
	switch (termination(self, lexer, 0)) {
		case TERMINATION_NONE:
			return SCAN_NEXT;
		case TERMINATION_INCLUSIVE:
			adv(self, lexer);
			mark(self, lexer);
			if (container_at(self, 0) != CONTAINER_BRACKET) dedent(self);
			stack_pop(&self->containers);
			return accept_marked(lexer, TOKEN_TERMINATION);
		case TERMINATION_EXCLUSIVE:
			stack_pop(&self->containers);
			return accept_marked(lexer, TOKEN_TERMINATION);
	}
	return SCAN_NEXT;
}

// A character of a string literal; before trivia, which strings keep.
static enum scan scan_string(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (valid[TOKEN_STRING_BLOB] && !lexer->eof(lexer) && next != '\\' && next != '"') {
		adv(self, lexer);
		return accept(self, lexer, TOKEN_STRING_BLOB);
	}
	return SCAN_NEXT;
}

// The unit right after a number: "%", or letters.
static enum scan scan_unit(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!valid[TOKEN_UNIT] || !self->immediate) return SCAN_NEXT;
	if (next == '%') {
		adv(self, lexer);
		return accept(self, lexer, TOKEN_UNIT);
	}
	if (next >= 'a' && next <= 'z') {
		while (next >= 'a' && next <= 'z') adv(self, lexer);
		return accept(self, lexer, TOKEN_UNIT);
	}
	return SCAN_NEXT;
}

// The end of an expression embedded in markup ("#x"): unless an
// argument list or field follows directly, or an "else".  A ";" ends it
// and is part of it.
static enum scan scan_inlined_item_end(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!valid[TOKEN_INLINED_ITEM_END]) return SCAN_NEXT;
	if (self->immediate) {
		if (valid[TOKEN_IMMEDIATE_BRACK] && next == '[') return accept(self, lexer, TOKEN_IMMEDIATE_BRACK);
		if (valid[TOKEN_IMMEDIATE_PAREN] && next == '(') return accept(self, lexer, TOKEN_IMMEDIATE_PAREN);
	}
	if (valid[TOKEN_ELSE]) {
		// After a branch: trivia, then "else" or the end.
		if (scan_space(self, lexer)) return SCAN_TOKEN;
		if (scan_comment(self, lexer)) return SCAN_TOKEN;
		if (!eat_else(self, lexer)) return accept_marked(lexer, TOKEN_INLINED_ITEM_END);
		if (!is_id_continue(next) && next != '-') return accept(self, lexer, TOKEN_ELSE);
		return accept_marked(lexer, TOKEN_INLINED_ITEM_END);
	}
	if (next == '.') {
		// A field ("#a.b", "#a._b") goes on; "#a." ends before the dot.
		adv(self, lexer);
		if (next == '_') {
			adv(self, lexer);
			if (is_id_continue(next) || next == '-') return SCAN_NONE;
		}
		else if (is_id_start(next)) {
			return SCAN_NONE;
		}
		return accept_marked(lexer, TOKEN_INLINED_ITEM_END);
	}
	if (next == ';') {
		adv(self, lexer);
		mark(self, lexer);
	}
	return accept_marked(lexer, TOKEN_INLINED_ITEM_END);
}

// Trivia, and what starts with "/": the fraction bar of math, and the
// term marker "/ " at a line start.
static enum scan scan_trivia(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (scan_space(self, lexer)) return SCAN_TOKEN;
	if (next != '/') return SCAN_NEXT;
	uint32_t column = lexer->get_column(lexer);
	if (scan_comment(self, lexer)) return SCAN_TOKEN;
	// The "/" is consumed.
	if (valid[TOKEN_MATH_FRAC]) return accept(self, lexer, TOKEN_MATH_FRAC);
	if (is_sp(next) || is_lb(next)) {
		if (valid[TOKEN_LINE_START_CHECK]) {
			self->line_start = true;
			return accept_marked(lexer, TOKEN_LINE_START_CHECK);
		}
		if (valid[TOKEN_TERM] && self->line_start) {
			self->line_start = false;
			redent(self, column);
			return accept(self, lexer, TOKEN_TERM);
		}
	}
	return SCAN_NEXT;
}

// Zero-width, at the start of a line: whether a heading, item or term
// marker may follow.
static enum scan scan_line_start(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!valid[TOKEN_LINE_START_CHECK]) return SCAN_NEXT;
	bool marker = false;
	if (next == '=') {
		while (next == '=') adv(self, lexer);
		marker = true;
	}
	else if (next == '-' || next == '+') {
		adv(self, lexer);
		marker = true;
	}
	else if (next >= '0' && next <= '9') {
		while (next >= '0' && next <= '9') adv(self, lexer);
		if (next == '.') {
			adv(self, lexer);
			marker = true;
		}
	}
	if (marker && (is_sp(next) || is_lb(next) || lexer->eof(lexer))) self->line_start = true;
	return accept_marked(lexer, TOKEN_LINE_START_CHECK);
}

// Zero-width tokens valid only right after the previous token.
static enum scan scan_immediate(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!self->immediate) return SCAN_NEXT;
	if (valid[TOKEN_IMMEDIATE_BRACK] && next == '[') return accept(self, lexer, TOKEN_IMMEDIATE_BRACK);
	if (valid[TOKEN_IMMEDIATE_PAREN] && next == '(') return accept(self, lexer, TOKEN_IMMEDIATE_PAREN);
	if (valid[TOKEN_IMMEDIATE_IDENT] && (is_id_start(next) || next == '_')) {
		return accept(self, lexer, TOKEN_IMMEDIATE_IDENT);
	}
	if (valid[TOKEN_IMMEDIATE_MATH_CALL] && next == '(') return accept(self, lexer, TOKEN_IMMEDIATE_MATH_CALL);
	// A named argument "name: value" in math, but not the shorthands
	// ":=" and "::=" (Typst reads "m:=" as "m" then ":=").  The colon
	// itself stays an ordinary token.
	if (valid[TOKEN_IMMEDIATE_MATH_COLON] && next == ':') {
		mark(self, lexer);
		adv(self, lexer);
		if (next == ':') adv(self, lexer);
		if (next == '=') return SCAN_NONE;
		return accept_marked(lexer, TOKEN_IMMEDIATE_MATH_COLON);
	}
	if (valid[TOKEN_IMMEDIATE_MATH_APPLY] && (next == '(' || next == '[' || next == '{')) {
		return accept(self, lexer, TOKEN_IMMEDIATE_MATH_APPLY);
	}
	if (valid[TOKEN_IMMEDIATE_MATH_PRIME] && next == '\'') {
		while (next == '\'') adv(self, lexer);
		return accept(self, lexer, TOKEN_IMMEDIATE_MATH_PRIME);
	}
	if (valid[TOKEN_IMMEDIATE_MATH_FIELD] && next == '.') {
		adv(self, lexer);
		if (is_id_start(next)) return accept(self, lexer, TOKEN_IMMEDIATE_MATH_FIELD);
		return SCAN_NONE;
	}
	return SCAN_NEXT;
}

// The zero-width tokens that open containers, and those of markup.
static enum scan scan_open(struct scanner *self, TSLexer *lexer, const bool *valid) {
	// Right after an item marker: another marker on the same line nests
	// an item ("- - b", "2. 1. b").  Open an indented block at its
	// column, as for an item on the next line, and let it start a line.
	// Otherwise the item's barrier.  Both are zero-width.
	if (valid[TOKEN_NESTED_INDENT] && valid[TOKEN_BARRIER]) {
		uint32_t column = lexer->get_column(lexer);
		bool marker = false;
		if (next == '-' || next == '+') {
			adv(self, lexer);
			marker = true;
		}
		else if (next >= '0' && next <= '9') {
			while (next >= '0' && next <= '9') adv(self, lexer);
			if (next == '.') {
				adv(self, lexer);
				marker = true;
			}
		}
		if (marker && (is_sp(next) || is_lb(next) || lexer->eof(lexer))) {
			indent(self, column);
			self->line_start = true;
			return accept_marked(lexer, TOKEN_NESTED_INDENT);
		}
		stack_push(&self->containers, CONTAINER_BARRIER);
		return accept_marked(lexer, TOKEN_BARRIER);
	}
	if (valid[TOKEN_SECTION]) {
		stack_push(&self->containers, CONTAINER_SECTION + self->heading_level);
		return accept(self, lexer, TOKEN_SECTION);
	}
	if (valid[TOKEN_BARRIER]) {
		stack_push(&self->containers, CONTAINER_BARRIER);
		return accept(self, lexer, TOKEN_BARRIER);
	}
	if (valid[TOKEN_CONTENT] && next == '[') {
		adv(self, lexer);
		indent(self, 0);
		stack_push(&self->containers, CONTAINER_CONTENT);
		return accept(self, lexer, TOKEN_CONTENT);
	}
	if (valid[TOKEN_STRONG] && next == '*') {
		adv(self, lexer);
		indent(self, 0);
		stack_push(&self->containers, CONTAINER_STRONG);
		return accept(self, lexer, TOKEN_STRONG);
	}
	if (valid[TOKEN_EMPH] && next == '_') {
		adv(self, lexer);
		indent(self, 0);
		stack_push(&self->containers, CONTAINER_EMPH);
		return accept(self, lexer, TOKEN_EMPH);
	}
	if (valid[TOKEN_BRACKET] && next == '[') {
		adv(self, lexer);
		stack_push(&self->containers, CONTAINER_BRACKET);
		return accept(self, lexer, TOKEN_BRACKET);
	}
	return SCAN_NEXT;
}

// Heading and item markers, at a line start.
static enum scan scan_marker(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!self->line_start) return SCAN_NEXT;
	if (valid[TOKEN_HEAD_1] && next == '=') {
		uint8_t count = 0;
		while (next == '=') {
			adv(self, lexer);
			if (count < 255) count++;
		}
		if (!is_sp(next) && !is_lb(next) && !lexer->eof(lexer)) return SCAN_NONE;
		// A heading no deeper than the current section ends it.
		if (self->containers.len > 0 && container_at(self, 0) >= CONTAINER_SECTION) {
			if (count <= container_at(self, 0) - CONTAINER_SECTION) {
				stack_pop(&self->containers);
				return accept_marked(lexer, TOKEN_TERMINATION);
			}
		}
		self->heading_level = count;
		self->line_start = false;
		switch (count) {
			case 1: return accept(self, lexer, TOKEN_HEAD_1);
			case 2: return accept(self, lexer, TOKEN_HEAD_2);
			case 3: return accept(self, lexer, TOKEN_HEAD_3);
			case 4: return accept(self, lexer, TOKEN_HEAD_4);
			case 5: return accept(self, lexer, TOKEN_HEAD_5);
			default: return accept(self, lexer, TOKEN_HEAD_P);
		}
	}
	if (valid[TOKEN_ITEM]) {
		uint32_t column = lexer->get_column(lexer);
		if (next == '-' || next == '+') {
			adv(self, lexer);
		}
		else if (next >= '0' && next <= '9') {
			while (next >= '0' && next <= '9') adv(self, lexer);
			if (next != '.') return SCAN_NONE;
			adv(self, lexer);
		}
		else {
			return SCAN_NEXT;
		}
		if (!is_sp(next) && !is_lb(next) && !lexer->eof(lexer)) return SCAN_NONE;
		self->line_start = false;
		redent(self, column);
		return accept(self, lexer, TOKEN_ITEM);
	}
	return SCAN_NEXT;
}

// "_" and "*" between alphanumeric characters, which are text.
static enum scan scan_anti_markup(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!valid[TOKEN_ANTI_MARKUP] || !is_word_part(next)) return SCAN_NEXT;
	adv(self, lexer);
	if (next != '_' && next != '*') return SCAN_NONE;
	adv(self, lexer);
	if (!is_word_part(next)) return SCAN_NONE;
	adv(self, lexer);
	return accept(self, lexer, TOKEN_ANTI_MARKUP);
}

// Math: identifiers (two letters or more), single letters, and the end
// of a group.
static enum scan scan_math(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (valid[TOKEN_MATH_IDENT] && is_id_start(next)) {
		adv(self, lexer);
		self->immediate = true;
		if (valid[TOKEN_MATH_LETTER] && (next == '_' || !is_id_continue(next))) {
			return accept(self, lexer, TOKEN_MATH_LETTER);
		}
		while (next != '_' && is_id_continue(next)) adv(self, lexer);
		return accept(self, lexer, TOKEN_MATH_IDENT);
	}
	if (valid[TOKEN_MATH_GROUP_END]) {
		if (next == ')' || next == ']' || next == '}') {
			adv(self, lexer);
			return accept(self, lexer, TOKEN_MATH_GROUP_END);
		}
		// An unclosed group ends with the formula.
		if (next == '$') return accept(self, lexer, TOKEN_MATH_GROUP_END);
		if (next == '|') {
			adv(self, lexer);
			if (next != ']') return SCAN_NONE;
			adv(self, lexer);
			return accept(self, lexer, TOKEN_MATH_GROUP_END);
		}
	}
	return SCAN_NEXT;
}

// Whether "else" follows, then "[", "{", "/" or a space.  Consumes it.
static bool else_follows(struct scanner *self, TSLexer *lexer) {
	if (!eat_else(self, lexer)) return false;
	return next == '[' || next == '{' || next == '/' || is_sp(next);
}

// After a branch: "else", or the end of the statement.
static enum scan scan_else(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!valid[TOKEN_ELSE]) return SCAN_NEXT;
	if (valid[TOKEN_BLOCKED_EXPR_END]) {
		// In a code block.  Comments may stand between the branch and
		// its "else", as in Typst: the end token then stops before the
		// first one.
		bool comment = false;
		for (;;) {
			if (is_sp(next) || is_lb(next)) {
				adv(self, lexer);
			}
			else if (next == '/') {
				if (!comment) mark(self, lexer);
				if (!skip_comment(self, lexer)) return accept_marked(lexer, TOKEN_BLOCKED_EXPR_END);
				comment = true;
			}
			else {
				break;
			}
		}
		if (!else_follows(self, lexer)) return accept_marked(lexer, TOKEN_BLOCKED_EXPR_END);
		// The whitespace up to "else": extra, as is the whitespace up to
		// the comments (marked), which come before "else".
		if (comment) return accept_marked(lexer, LEX_LB);
		return accept(self, lexer, TOKEN_ELSE);
	}
	// Without an "e" here there is no "else": go on to the other tokens,
	// such as the end of "#let x = if c {..}" at a newline.
	if (next != 'e') return SCAN_NEXT;
	if (!else_follows(self, lexer)) return SCAN_NONE;
	return accept(self, lexer, TOKEN_ELSE);
}

// The end of an expression in a code block: at "}", ";" or a line break
// (unless a "." on a later line continues it).
static enum scan scan_blocked_expr_end(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!valid[TOKEN_BLOCKED_EXPR_END]) return SCAN_NEXT;
	if (next == '}') return accept_marked(lexer, TOKEN_BLOCKED_EXPR_END);
	if (next == ';') {
		adv(self, lexer);
		return accept(self, lexer, TOKEN_BLOCKED_EXPR_END);
	}
	if (!is_lb(next)) return SCAN_NONE;
	adv(self, lexer);
	for (;;) {
		if (is_lb(next) || is_sp(next)) adv(self, lexer);
		else if (next != '/' || !skip_comment(self, lexer)) break;
	}
	if (next == '.') return SCAN_NONE;
	return accept_marked(lexer, TOKEN_BLOCKED_EXPR_END);
}

// The end of a statement embedded in markup ("#let x = 1"): at ";",
// the end of the line, "]" or the end of input.
static enum scan scan_inlined_stmt_end(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!valid[TOKEN_INLINED_STMT_END]) return SCAN_NEXT;
	while (is_sp(next)) adv(self, lexer);
	if (next == ';') {
		adv(self, lexer);
		return accept(self, lexer, TOKEN_INLINED_STMT_END);
	}
	if (lexer->eof(lexer) || next == ']' || is_lb(next)) {
		return accept_marked(lexer, TOKEN_INLINED_STMT_END);
	}
	return SCAN_NONE;
}

// Indentation of the next line, for the blocks of items and terms.
static enum scan scan_indentation(struct scanner *self, TSLexer *lexer, const bool *valid) {
	if (!valid[TOKEN_INDENT] && !valid[TOKEN_DEDENT]) return SCAN_NEXT;
	while (is_lb(next) || is_sp(next)) adv(self, lexer);
	// A container ends: so does the block.
	if (termination(self, lexer, 0) != TERMINATION_NONE) {
		if (!valid[TOKEN_DEDENT]) return SCAN_NONE;
		dedent(self);
		return accept_marked(lexer, TOKEN_DEDENT);
	}
	if (self->indentation.len == 0) return SCAN_NONE;
	if (next == ']') {
		if (!valid[TOKEN_DEDENT]) return SCAN_NONE;
		dedent(self);
		return accept_marked(lexer, TOKEN_DEDENT);
	}
	uint32_t column = lexer->get_column(lexer);
	uint32_t current = *stack_top(&self->indentation);
	if (column > current) {
		if (!valid[TOKEN_INDENT]) return SCAN_NONE;
		indent(self, column);
		return accept_marked(lexer, TOKEN_INDENT);
	}
	if (column < current) {
		// Back, but not as far as the enclosing block: the same block.
		if (self->indentation.len > 1 && valid[TOKEN_REDENT]) {
			if (column > self->indentation.items[self->indentation.len - 2]) {
				redent(self, column);
				return accept_marked(lexer, TOKEN_REDENT);
			}
		}
		if (!valid[TOKEN_DEDENT]) return SCAN_NONE;
		dedent(self);
		return accept_marked(lexer, TOKEN_DEDENT);
	}
	return SCAN_NONE;
}

typedef enum scan (*scan_fn)(struct scanner *, TSLexer *, const bool *);

static const scan_fn scan_fns[] = {
	scan_shebang,
	scan_immediate_set,
	scan_label,
	scan_raw,
	scan_url,
	scan_termination,
	scan_string,
	scan_unit,
	scan_inlined_item_end,
	scan_trivia,
	scan_line_start,
	scan_immediate,
	scan_open,
	scan_marker,
	scan_anti_markup,
	scan_math,
	scan_else,
	scan_blocked_expr_end,
	scan_inlined_stmt_end,
	scan_indentation,
};

static bool scan_context(struct scanner *self, TSLexer *lexer, const bool *valid) {
	for (size_t i = 0; i < sizeof scan_fns / sizeof *scan_fns; i++) {
		switch (scan_fns[i](self, lexer, valid)) {
			case SCAN_NEXT: continue;
			case SCAN_TOKEN: return true;
			case SCAN_NONE: return false;
		}
	}
	return false;
}

// The tokens of lexer/tokens.js. ///////////////////////////////////////

// With the tokens valid in the parse state; those of tree-sitter's error
// recovery state; or, when no valid token matches, the general tokens of
// the parse state's mode (as tree-sitter's own lexer, whose states hold
// the tokens of similar parse states, would lex an invalid token for
// the parser to recover from).
enum lex_mode { LEX_NORMAL, LEX_ERROR, LEX_INVALID };

// Lex with the DFA.  The context scan may have consumed characters
// (self->buf): the DFA runs over them first, then goes on reading.
// `stuck' tells that the token ends before what was consumed, too late
// to mark.
static bool scan_lexical(struct scanner *self, TSLexer *lexer, const bool *valid_symbols, enum lex_mode mode, bool *stuck) {
	bool valid[LEX_COUNT];
	uint8_t modes = 0;
	if (mode == LEX_INVALID) {
		// The mode of the parse state: that of its single-mode tokens.
		for (int i = 0; i < LEX_COUNT; i++) {
			uint8_t m = lex_modes[i];
			if (valid_symbols[i] && (m == 1 || m == 2 || m == 4)) modes |= m;
		}
	}
	for (int i = 0; i < LEX_COUNT; i++) {
		if (mode == LEX_NORMAL) valid[i] = valid_symbols[i];
		else if (mode == LEX_ERROR) valid[i] = lex_recovery[i];
		else valid[i] = (lex_modes[i] & modes) && !lex_variant[i];
	}
	// As in tree-sitter, keywords are lexed as the word token.
	bool keywords = false;
	for (unsigned k = 0; k < LEX_KEYWORD_COUNT; k++) {
		if (valid[lex_keywords[k].token]) keywords = true;
	}
	if (keywords) valid[LEX_WORD] = true;

	unsigned consumed = self->n;
	if (consumed > SCAN_BUF) return false;
	uint16_t state = 0;
	int result = -1;
	unsigned result_end = 0;
	for (unsigned pos = 0;; pos++) {
		int done = lex_completion(state, valid);
		if (done >= 0) {
			result = done;
			result_end = pos;
			if (pos >= consumed) mark(self, lexer);
		}
		int32_t c;
		if (pos < consumed) c = self->buf[pos];
		else if (lexer->eof(lexer)) break;
		else c = next;
		int to = lex_step(state, c, valid, done);
		if (to < 0) break;
		state = to;
		if (pos >= consumed) adv(self, lexer);
	}
	if (result < 0) return false;
	if (result_end < consumed && result_end != self->marked) {
		*stuck = true;
		return false;
	}
	if (result == LEX_WORD && keywords && result_end <= SCAN_BUF) {
		int keyword = lex_keyword(self->buf, result_end);
		if (keyword >= 0 && (mode != LEX_NORMAL || valid_symbols[keyword])) {
			result = keyword;
		}
	}
	lexer->result_symbol = result;
	return true;
}

// Return the zero-width extra that has the next call lex from here with
// the DFA alone: the parse state stays the same, and tree-sitter's lexer
// cannot go back otherwise.
static bool hint(struct scanner *self, TSLexer *lexer, const bool *valid_symbols) {
	if (self->marked != 0 || !valid_symbols[TOKEN_HINT]) return false;
	self->lexical_only = true;
	lexer->result_symbol = TOKEN_HINT;
	return true;
}

// The tree-sitter interface. ///////////////////////////////////////////

void *tree_sitter_typst_external_scanner_create() {
	struct scanner *self = calloc(1, sizeof *self);
	return self;
}

void tree_sitter_typst_external_scanner_destroy(void *payload) {
	struct scanner *self = payload;
	free(self->indentation.items);
	free(self->containers.items);
	free(self->delimiters.items);
	free(self);
}

unsigned tree_sitter_typst_external_scanner_serialize(void *payload, char *buffer) {
	struct scanner *self = payload;
	unsigned written = 0;
	written += stack_serialize(&self->indentation, buffer + written);
	written += stack_serialize(&self->containers, buffer + written);
	buffer[written++] = self->immediate;
	buffer[written++] = self->heading_level;
	buffer[written++] = self->line_start;
	buffer[written++] = self->raw_level;
	buffer[written++] = self->lexical_only;
	return written;
}

void tree_sitter_typst_external_scanner_deserialize(void *payload, const char *buffer, unsigned length) {
	struct scanner *self = payload;
	self->indentation.len = 0;
	self->containers.len = 0;
	self->delimiters.len = 0;
	self->immediate = false;
	self->heading_level = 0;
	self->line_start = false;
	self->raw_level = 0;
	self->lexical_only = false;
	if (length == 0) {
		indent(self, 0);
		return;
	}
	unsigned read = 0;
	read += stack_deserialize(&self->indentation, buffer + read);
	read += stack_deserialize(&self->containers, buffer + read);
	self->immediate = buffer[read++];
	self->heading_level = buffer[read++];
	self->line_start = buffer[read++];
	self->raw_level = buffer[read++];
	self->lexical_only = buffer[read++];
}

bool tree_sitter_typst_external_scanner_scan(void *payload, TSLexer *lexer, const bool *valid_symbols) {
	struct scanner *self = payload;
	self->n = 0;
	self->marked = 0;
	lexer->mark_end(lexer);
	bool stuck = false;

	// After a syntax error every token is valid: lex without context.
	if (valid_symbols[TOKEN_RECOVERY]) {
		return scan_lexical(self, lexer, valid_symbols, LEX_ERROR, &stuck);
	}
	if (self->lexical_only) {
		self->lexical_only = false;
	}
	else if (scan_context(self, lexer, valid_symbols)) {
		return true;
	}
	if (scan_lexical(self, lexer, valid_symbols, LEX_NORMAL, &stuck)) return true;
	if (stuck) return hint(self, lexer, valid_symbols);

	// No valid token here: lex an invalid one, for the parser to report
	// and recover from.  (Tree-sitter would lex again with the tokens of
	// error recovery; and its own lexer, which has no tokens, would take
	// anything for the end of input.)
	if (self->n == 0 && lexer->eof(lexer)) return false;
	if (scan_lexical(self, lexer, valid_symbols, LEX_INVALID, &stuck)) return true;
	if (stuck) return hint(self, lexer, valid_symbols);
	if (scan_lexical(self, lexer, valid_symbols, LEX_ERROR, &stuck)) return true;
	if (stuck) return hint(self, lexer, valid_symbols);
	return false;
}

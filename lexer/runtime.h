// The DFA runtime, appended to the tables by lexer/generate.js.
//
// The scanner steps the DFA one character at a time: lex_completion says
// which valid token the current state completes, if any, and lex_next
// moves on a character (lex_step).  Between them they decide as tree-sitter's lexer
// would: a state that completes a token moves on only towards tokens of
// no lower precedence.

// Whether token a wins over token b when both match the same text.
static bool lex_prefer(int a, int b) {
	if (lex_prec[a] != lex_prec[b]) return lex_prec[a] > lex_prec[b];
	if (lex_implicit[a] != lex_implicit[b]) return lex_implicit[a] > lex_implicit[b];
	return a < b;
}

// The valid token the state completes, or -1.
static int lex_completion(uint16_t state, const bool *valid) {
	int best = -1;
	for (uint16_t k = lex_comp_start[state]; k < lex_comp_start[state + 1]; k++) {
		int token = lex_comps[k];
		if (!valid[token]) continue;
		if (best < 0 || lex_prefer(token, best)) best = token;
	}
	return best;
}

static bool lex_in_ranges(const struct lex_transition *t, int32_t c) {
	uint16_t lo = t->range_start, hi = t->range_end;
	while (lo < hi) {
		uint16_t mid = lo + (hi - lo) / 2;
		if (c < lex_ranges[mid].lo) hi = mid;
		else if (c > lex_ranges[mid].hi) lo = mid + 1;
		else return true;
	}
	return false;
}

// The state after c, or -1.  `done' is the token the state completes
// (or -1): the move must lead to a valid token of no lower precedence.
static int lex_step(uint16_t state, int32_t c, const bool *valid, int done) {
	for (uint16_t k = lex_trans_start[state]; k < lex_trans_start[state + 1]; k++) {
		const struct lex_transition *t = &lex_trans[k];
		if (!lex_in_ranges(t, c)) continue;
		bool any = false;
		int prec = 0;
		for (uint16_t m = t->move_start; m < t->move_end; m++) {
			int token = lex_moves[m];
			if (!valid[token]) continue;
			if (!any || lex_prec[token] > prec) prec = lex_prec[token];
			any = true;
		}
		if (!any) return -1;
		if (done >= 0 && prec < lex_prec[done]) return -1;
		return t->target;
	}
	return -1;
}

// The keyword spelled by text[0..len), or -1.
static int lex_keyword(const int32_t *text, unsigned len) {
	for (unsigned k = 0; k < LEX_KEYWORD_COUNT; k++) {
		const char *word = lex_keywords[k].text;
		unsigned i = 0;
		while (i < len && word[i] != '\0' && (int32_t)(unsigned char)word[i] == text[i]) i++;
		if (i == len && word[i] == '\0') return lex_keywords[k].token;
	}
	return -1;
}

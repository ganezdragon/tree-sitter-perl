// cc -std=c11 -Isrc test/scanner.c -o test-scanner && ./test-scanner
#include <assert.h>
#include "../src/scanner.c"

typedef struct {
  TSLexer lexer;
  const char *next;
} Input;

static void next_char(TSLexer *lexer, bool skip) {
  (void)skip;
  Input *input = (Input *)lexer;
  lexer->lookahead = (unsigned char)*input->next;
  if (lexer->lookahead) input->next++;
}

static void mark(TSLexer *lexer) { (void)lexer; }

static int token(Scanner *scanner, enum TokenType expected, const char *text) {
  bool valid[AUTOMATIC_SEMICOLON + 1] = {0};
  valid[expected] = true;
  Input input = {.lexer = {.advance = next_char, .mark_end = mark}, .next = text};
  next_char(&input.lexer, false);
  if (!scan(scanner, &input.lexer, valid)) return -1;
  return input.lexer.result_symbol;
}

int main(void) {
  Scanner scanner = {0}, restored = {0};
  char state[TREE_SITTER_SERIALIZATION_BUFFER_SIZE];
  assert(token(&scanner, START_DELIMITER_SEARCH_REPLACE, "/") == START_DELIMITER_SEARCH_REPLACE);
  unsigned length = serialize(&scanner, state);
  assert(token(&scanner, SEARCH_REPLACE_CONTENT, "/") == SEPARATOR_DELIMITER_SEARCH_REPLACE);
  deserialize(&scanner, state, length);
  assert(token(&scanner, SEARCH_REPLACE_CONTENT, "/") == SEPARATOR_DELIMITER_SEARCH_REPLACE);
  length = serialize(&scanner, state);
  deserialize(&restored, state, length);
  assert(token(&restored, SEARCH_REPLACE_CONTENT, "/") == END_DELIMITER_SEARCH_REPLACE);
  assert(serialize(&restored, state) == 0);

  assert(token(&scanner, HEREDOC_START_IDENTIFIER, "~'A'") == HEREDOC_START_IDENTIFIER);
  assert(token(&scanner, HEREDOC_START_IDENTIFIER, "~ ") == -1);
  assert(token(&scanner, HEREDOC_START_IDENTIFIER, "~'unclosed") == -1);
  assert(token(&scanner, HEREDOC_START_IDENTIFIER, "B") == HEREDOC_START_IDENTIFIER);
  assert(token(&scanner, IMAGINARY_HEREDOC_START, "\n") == IMAGINARY_HEREDOC_START);
  length = serialize(&scanner, state);
  deserialize(&restored, state, length);
  char replay[sizeof(state)];
  assert(serialize(&restored, replay) == length);
  assert(memcmp(replay, state, length) == 0);
  assert(token(&restored, HEREDOC_CONTENT, "$x") == HEREDOC_CONTENT);
  assert(token(&restored, HEREDOC_CONTENT, "\n A") == HEREDOC_END_IDENTIFIER);
  assert(token(&restored, IMAGINARY_HEREDOC_START, "\n") == IMAGINARY_HEREDOC_START);
  assert(token(&restored, HEREDOC_CONTENT, "$x") == -1);
  Input line = {.lexer = {.advance = next_char, .mark_end = mark}, .next = "some text $x"};
  next_char(&line.lexer, false);
  const bool content[] = {[HEREDOC_CONTENT] = true, [AUTOMATIC_SEMICOLON] = false};
  assert(scan(&restored, &line.lexer, content));
  assert(line.lexer.lookahead == '$');
  assert(token(&restored, HEREDOC_CONTENT, "\n B") == HEREDOC_CONTENT);
  assert(token(&restored, HEREDOC_CONTENT, "\nB") == HEREDOC_END_IDENTIFIER);

  deserialize(&scanner, NULL, 0);
  assert(serialize(&scanner, state) == 0);
  char name[sizeof(state) - SNAPSHOT_HEADER - HEREDOC_HEADER + 2];
  memset(name, 'X', sizeof(name));
  name[sizeof(name) - 1] = '\0';
  assert(token(&scanner, HEREDOC_START_IDENTIFIER, name) == -1);
  assert(serialize(&scanner, state) == 0);
  assert(token(&scanner, HEREDOC_START_IDENTIFIER, name + 1) == HEREDOC_START_IDENTIFIER);
  assert(token(&scanner, HEREDOC_START_IDENTIFIER, "B") == -1);
  length = serialize(&scanner, state);
  assert(length == sizeof(state));
  deserialize(&restored, state, length);
  name[0] = '\n';
  assert(token(&restored, IMAGINARY_HEREDOC_START, name) == IMAGINARY_HEREDOC_START);
  assert(token(&restored, HEREDOC_CONTENT, name) == HEREDOC_END_IDENTIFIER);
  assert(serialize(&restored, state) == 0);

  // Check the multi-byte path independently of the locale's iswalnum rules.
  const char snapshot[] = {0, 0, 0, 0, 2, 5, 0, 0, '\xC4', 1};
  deserialize(&restored, snapshot, sizeof(snapshot));
  assert(token(&restored, HEREDOC_CONTENT, "\nD") == HEREDOC_CONTENT);
  assert(token(&restored, HEREDOC_CONTENT, "\n\xC4") == HEREDOC_END_IDENTIFIER);
}

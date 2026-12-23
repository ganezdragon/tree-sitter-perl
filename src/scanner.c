#include <tree_sitter/parser.h>

#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <wctype.h>

enum TokenType {
  SCALAR_VARIABLE_EXTERNAL,
  START_DELIMITER,
  END_DELIMITER,
  STRING_CONTENT,
  STRING_SINGLE_QUOTED_CONTENT,
  STRING_SINGLE_Q_QUOTED_CONTENT,
  STRING_QQ_QUOTED_CONTENT,
  STRING_DOUBLE_QUOTED_CONTENT,
  START_DELIMITER_QW,
  ELEMENT_IN_QW,
  END_DELIMITER_QW,
  START_DELIMITER_REGEX,
  START_DELIMITER_SLASH,
  REGEX_PATTERN,
  END_DELIMITER_REGEX,
  START_DELIMITER_SEARCH_REPLACE,
  SEARCH_REPLACE_CONTENT,
  SEPARATOR_DELIMITER_SEARCH_REPLACE,
  END_DELIMITER_SEARCH_REPLACE,
  START_DELIMITER_TRANSLITERATION,
  TRANSLITERATION_CONTENT,
  SEPARATOR_DELIMITER_TRANSLITERATION,
  END_DELIMITER_TRANSLITERATION,
  IMAGINARY_HEREDOC_START,
  HEREDOC_START_IDENTIFIER,
  HEREDOC_CONTENT,
  HEREDOC_END_IDENTIFIER,
  POD_CONTENT,
  DATA_NOT_FOR_COMPILER,
  AUTOMATIC_SEMICOLON,
};

// Reserve five snapshot bytes for the opening delimiter and scanner flags.
// Each pending heredoc is one record: two length bytes, flags, then the name.
enum { SNAPSHOT_HEADER = 5, HEREDOC_HEADER = 3, INTERPOLATE = 1, INDENT = 2 };

typedef struct {
  int32_t start_delimiter_char;
  int32_t end_delimiter_char;
  bool is_separator_delimiter_parsed;
  bool is_delimiter_enclosing;
  bool in_heredoc_body;
  unsigned pending_size;
  uint8_t pending[TREE_SITTER_SERIALIZATION_BUFFER_SIZE - SNAPSHOT_HEADER];
} Scanner;

static void advance(TSLexer *lexer) {
  lexer->advance(lexer, false);
}

static void skip(TSLexer *lexer) {
  lexer->advance(lexer, true);
}

// runs over spaces like a champ
static void run_over_spaces(TSLexer *lexer) {
  while (iswspace(lexer->lookahead))
    skip(lexer);
}

// runs with the spaces using advance
static void run_with_spaces(TSLexer *lexer) {
  while (iswspace(lexer->lookahead))
    advance(lexer);
}

static bool is_identifier(TSLexer *lexer) {
  return (iswalnum(lexer->lookahead) || lexer->lookahead == '_');
}

static int32_t get_end_delimiter(Scanner *scanner) {
  return scanner->end_delimiter_char;
}

static bool handle_interpolation(Scanner *scanner, TSLexer *lexer, enum TokenType surrounding_token) {
  if (lexer->lookahead == '$') {
    // allow $ to be last character in a regex
    if (surrounding_token == SEARCH_REPLACE_CONTENT || surrounding_token == REGEX_PATTERN) {
      advance(lexer);
      run_with_spaces(lexer);
      if (lexer->lookahead == get_end_delimiter(scanner)) {
        lexer->result_symbol = surrounding_token;
        lexer->mark_end(lexer);
        return true;
      }
    }
    return false;
  }

  return false;
}

static bool handle_escape_sequence(TSLexer *lexer, enum TokenType surrounding_token) {
  // escape sequences, only basic support as of now
  if (lexer->lookahead == '\\') {
    advance(lexer);
    // also, self end delimiter will be treated as string
    if (
        lexer->lookahead == 't' || lexer->lookahead == 'n' || lexer->lookahead == 'r' || lexer->lookahead == 'f' || lexer->lookahead == 'b' || lexer->lookahead == 'a' || lexer->lookahead == 'e') {
      // advance(lexer);
      lexer->mark_end(lexer);
      return false;
    } else {
      lexer->result_symbol = surrounding_token;
      advance(lexer);
      lexer->mark_end(lexer);
      return true;
    }
    return false;
  }
  return false;
}

static bool scan_nested_delimiters(Scanner *scanner, TSLexer *lexer, enum TokenType token_type) {
  while (lexer->lookahead) {
    if (lexer->lookahead == get_end_delimiter(scanner)) {
      lexer->result_symbol = token_type;
      advance(lexer);
      lexer->mark_end(lexer);
      return true;
    } else if (lexer->lookahead == scanner->start_delimiter_char) {
      lexer->result_symbol = token_type;
      advance(lexer);
      scan_nested_delimiters(scanner, lexer, token_type);
    } else if (lexer->lookahead == '\\') {
      advance(lexer);
      advance(lexer);
    } else {
      advance(lexer);
    }
  }
  lexer->mark_end(lexer);
  return false;
}

static void clear_delimiter(Scanner *scanner) {
  scanner->start_delimiter_char = 0;
  scanner->end_delimiter_char = 0;
  scanner->is_separator_delimiter_parsed = false;
  scanner->is_delimiter_enclosing = false;
}

static bool parse_delimited_and_interpolated_content(Scanner *scanner, TSLexer *lexer, enum TokenType token_type, enum TokenType ending_delimiter, bool can_escape, bool can_interpolate) {
  if (lexer->lookahead == get_end_delimiter(scanner)) {
    lexer->result_symbol = ending_delimiter;
    clear_delimiter(scanner);
    advance(lexer);
    lexer->mark_end(lexer);
    return true;
  } else {
    // oh boy! the interpolation
    if (can_interpolate && lexer->lookahead == '$') {
      return handle_interpolation(scanner, lexer, token_type);
    }
    // escape sequences, only basic support as of now
    if (can_escape && lexer->lookahead == '\\') {
      return handle_escape_sequence(lexer, token_type);
    }

    if (!lexer->lookahead) {
      lexer->mark_end(lexer);
      return false;
    }

    // handling nested delimiters qq { hello { from { the}}};
    if (lexer->lookahead == scanner->start_delimiter_char) {
      lexer->result_symbol = token_type;
      advance(lexer);
      return scan_nested_delimiters(scanner, lexer, token_type);
    }

    lexer->result_symbol = token_type;
    advance(lexer);
    lexer->mark_end(lexer);
    return true;
  }

  // shouldn't reach here
  return false;
}

static void set_end_delimiter(Scanner *scanner, int32_t start_delimiter) {
  // round, angle, square, curly
  scanner->is_delimiter_enclosing = true;
  if (start_delimiter == '(') {
    scanner->end_delimiter_char = ')';
  } else if (start_delimiter == '<') {
    scanner->end_delimiter_char = '>';
  } else if (start_delimiter == '[') {
    scanner->end_delimiter_char = ']';
  } else if (start_delimiter == '{') {
    scanner->end_delimiter_char = '}';
  } else {
    scanner->is_delimiter_enclosing = false;
    scanner->end_delimiter_char = start_delimiter;
  }
}

static bool process_separator_delimiter(Scanner *scanner, TSLexer *lexer, enum TokenType separator_token, enum TokenType end_token) {
  if (scanner->is_separator_delimiter_parsed) {
    lexer->result_symbol = end_token;
    clear_delimiter(scanner);
    advance(lexer);
    lexer->mark_end(lexer);
    return true;
  } else {
    lexer->result_symbol = separator_token;
    advance(lexer);
    lexer->mark_end(lexer);

    // if delimiter is {}, (), <>, []
    if (scanner->is_delimiter_enclosing) {
      run_over_spaces(lexer);

      if (lexer->lookahead == scanner->start_delimiter_char) {
        lexer->result_symbol = separator_token;
        advance(lexer);
        lexer->mark_end(lexer);

        scanner->is_separator_delimiter_parsed = true;

        return true;
      }

      return false;
    } else {
      scanner->is_separator_delimiter_parsed = true;

      return true;
    }

    return false;
  }
}

// Give a token type, parses the start delimiter,
// and keeps track of it in memory.
static bool parse_start_delimiter(Scanner *scanner, TSLexer *lexer, enum TokenType token_type) {
  run_over_spaces(lexer);

  scanner->start_delimiter_char = lexer->lookahead;
  set_end_delimiter(scanner, scanner->start_delimiter_char);

  // for substitute and tr/y usecase
  scanner->is_separator_delimiter_parsed = false;

  lexer->result_symbol = token_type;
  advance(lexer);
  lexer->mark_end(lexer);

  return true;
}

// A variable-length encoding keeps ASCII names compact without discarding
// the high bytes of non-ASCII identifiers.
static unsigned encode_char(uint32_t c, uint8_t bytes[5]) {
  unsigned n = 0;
  while (c >= 128) {
    bytes[n++] = (c & 127) | 128;
    c >>= 7;
  }
  bytes[n++] = c;
  return n;
}

static bool advance_word(Scanner *scanner, TSLexer *lexer) {
  unsigned available = sizeof(scanner->pending) - scanner->pending_size;
  if (available <= HEREDOC_HEADER) return false;
  uint8_t *record = scanner->pending + scanner->pending_size;
  unsigned size = HEREDOC_HEADER;
  bool has_space_before = false;
  bool allows_interpolation = true;
  bool allows_indent = lexer->lookahead == '~';
  if (allows_indent) advance(lexer);

  // <<\EOF, <<~\EOF
  if (lexer->lookahead == '\\') {
    allows_interpolation = false;
    advance(lexer);
  }

  // run over the spaces
  if (iswspace(lexer->lookahead)) {
    run_over_spaces(lexer);
    has_space_before = true;
  }

  int32_t quote = 0;
  if (
    lexer->lookahead == '\''
    || lexer->lookahead == '"'
    || lexer->lookahead == '`'
  ) {
    allows_interpolation = (lexer->lookahead == '\'') ? false : true;
    quote = lexer->lookahead;
    advance(lexer);
  }
  else if (has_space_before) {
    return false;
  }

  while (
    lexer->lookahead
    && is_identifier(lexer)
    && !(quote ? lexer->lookahead == quote : iswspace(lexer->lookahead))
  ) {
    uint8_t bytes[5];
    unsigned n = encode_char(lexer->lookahead, bytes);
    if (n > available - size) return false;
    memcpy(record + size, bytes, n);
    size += n;
    advance(lexer);
  }

  if (size == HEREDOC_HEADER) return false;
  if (quote) {
    if (lexer->lookahead != quote) return false;
    advance(lexer);
  }

  // Publish only complete records that fit in a scanner snapshot.
  record[0] = size & 255;
  record[1] = size >> 8;
  record[2] = (allows_indent ? INDENT : 0) | (allows_interpolation ? INTERPOLATE : 0);
  scanner->pending_size += size;
  return true;
}

static unsigned record_size(const uint8_t *record) {
  return record[0] | (record[1] << 8);
}

static bool exit_if_heredoc_end_delimiter(Scanner *scanner, TSLexer *lexer) {
  unsigned size = record_size(scanner->pending);
  unsigned offset = HEREDOC_HEADER;
  lexer->result_symbol = HEREDOC_CONTENT;
  while (lexer->lookahead && !iswspace(lexer->lookahead)) {
    uint8_t bytes[5];
    unsigned n = encode_char(lexer->lookahead, bytes);
    if (n > size - offset || memcmp(scanner->pending + offset, bytes, n)) {
      advance(lexer);
      return true;
    }
    offset += n;
    advance(lexer);
  }
  if (offset == size) {
    lexer->result_symbol = HEREDOC_END_IDENTIFIER;
    lexer->mark_end(lexer);
    scanner->in_heredoc_body = false;
    scanner->pending_size -= size;
    memmove(scanner->pending, scanner->pending + size, scanner->pending_size);
  }
  return true;
}

static bool isSpecialVariableIdentifier(TSLexer *lexer) {
  if (
    isdigit(lexer->lookahead) // 0-9
    // || lexer->lookahead == 'a' // ab
    // || lexer->lookahead == 'b'
    || lexer->lookahead == '!'
    || lexer->lookahead == '_'
    || lexer->lookahead == '"'
    // || lexer->lookahead == '#' // no longer supported as part of perl 5.30
    || lexer->lookahead == '$'
    || lexer->lookahead == '%'
    || lexer->lookahead == '&'
    || lexer->lookahead == '\''
    || lexer->lookahead == '('
    || lexer->lookahead == ')'
    // || lexer->lookahead == '*' // no longer supported as part of perl 5.30
    || lexer->lookahead == '+'
    || lexer->lookahead == '-'
    || lexer->lookahead == '.'
    || lexer->lookahead == '/'
    || lexer->lookahead == ':'
    || lexer->lookahead == ';'
    || lexer->lookahead == '<'
    || lexer->lookahead == '='
    || lexer->lookahead == '>'
    || lexer->lookahead == '?'
    || lexer->lookahead == '@'
    || lexer->lookahead == ']'
    || lexer->lookahead == '['
    || lexer->lookahead == '\\'
    || lexer->lookahead == '`'
    || lexer->lookahead == '|'
    || lexer->lookahead == '~'
  ) {
    return true;
  }
  return false;
}

static inline bool scan(Scanner *scanner, TSLexer *lexer, const bool *valid_symbols) {
  // on ERROR, external scanner is called with all valid_symbols to be true.
  // so for our usecase we need this logic.
  // ref - https://github.com/tree-sitter/tree-sitter/issues/1128
  if (
      valid_symbols[SCALAR_VARIABLE_EXTERNAL]
      && valid_symbols[START_DELIMITER]
      && valid_symbols[END_DELIMITER]
      && valid_symbols[STRING_CONTENT]
      && valid_symbols[STRING_SINGLE_QUOTED_CONTENT]
      && valid_symbols[STRING_SINGLE_Q_QUOTED_CONTENT]
      && valid_symbols[STRING_QQ_QUOTED_CONTENT]
      && valid_symbols[STRING_DOUBLE_QUOTED_CONTENT] && valid_symbols[START_DELIMITER_QW] && valid_symbols[END_DELIMITER_QW] && valid_symbols[START_DELIMITER_REGEX] && valid_symbols[REGEX_PATTERN] && valid_symbols[END_DELIMITER_REGEX] && valid_symbols[START_DELIMITER_SEARCH_REPLACE] && valid_symbols[SEARCH_REPLACE_CONTENT] && valid_symbols[SEPARATOR_DELIMITER_SEARCH_REPLACE] && valid_symbols[END_DELIMITER_SEARCH_REPLACE] && valid_symbols[START_DELIMITER_TRANSLITERATION] && valid_symbols[TRANSLITERATION_CONTENT] && valid_symbols[SEPARATOR_DELIMITER_TRANSLITERATION] && valid_symbols[END_DELIMITER_TRANSLITERATION] && valid_symbols[IMAGINARY_HEREDOC_START] && valid_symbols[HEREDOC_START_IDENTIFIER] && valid_symbols[HEREDOC_CONTENT] && valid_symbols[HEREDOC_END_IDENTIFIER] && valid_symbols[POD_CONTENT]
      && valid_symbols[DATA_NOT_FOR_COMPILER]
      && valid_symbols[START_DELIMITER_SLASH]
      && valid_symbols[AUTOMATIC_SEMICOLON]) {
    return false;
  }

  if (valid_symbols[SCALAR_VARIABLE_EXTERNAL]) {
    // run over spaces
    run_over_spaces(lexer);

    // some exit conditions
    if (!lexer->lookahead) {
      lexer->mark_end(lexer);
      return false;
    }
    
    bool met_identifier = false;
    // $_abc is not valid
    // ie, any scalar variable starting with special scalar identifier is not valid
    if (isSpecialVariableIdentifier(lexer)) {

      // special case for 0-9 and ab
      // NOTE/TODO: removed ab as of now
      // uncomment below two lines to make it work?
      if (
        // lexer->lookahead == 'a'
        // || lexer->lookahead == 'b'
        isdigit(lexer->lookahead)
      ) {
        advance(lexer);
        if (iswalnum(lexer->lookahead)) {
          lexer->result_symbol = SCALAR_VARIABLE_EXTERNAL;
          advance(lexer);
          met_identifier = true;
        }
        else {
          lexer->mark_end(lexer);
          return false;
        }
      }
      else {
        lexer->mark_end(lexer);
        return false;
      }
    }
    // # -> length of array. ex $#array
    else if (lexer->lookahead == '#' || lexer->lookahead == '*') {
      lexer->result_symbol = SCALAR_VARIABLE_EXTERNAL;
      advance(lexer);
    }
    // $^A
    else if (lexer->lookahead == '^') {
      lexer->result_symbol = SCALAR_VARIABLE_EXTERNAL;
      advance(lexer);
      if (iswupper(lexer->lookahead) && iswalpha(lexer->lookahead)) {
        advance(lexer);
        lexer->mark_end(lexer);
        return true;
      }
      else {
        lexer->mark_end(lexer);
        return false;
      }
    }

    while (is_identifier(lexer)) {
      lexer->result_symbol = SCALAR_VARIABLE_EXTERNAL;
      advance(lexer);
      met_identifier = true;
    }

    lexer->mark_end(lexer);
    return met_identifier;
  }

  if (valid_symbols[STRING_SINGLE_QUOTED_CONTENT]) {
    // end when you reach the final single quote '
    if (lexer->lookahead == '\'') {
      lexer->mark_end(lexer);
      advance(lexer);
      return false;
    }
    // check for escaped single quote \'
    else if (lexer->lookahead == '\\') {
      lexer->result_symbol = STRING_SINGLE_QUOTED_CONTENT;
      advance(lexer);

      if (lexer->lookahead == '\'') {
        advance(lexer);
      }
      lexer->mark_end(lexer);
      return true;
    }

    // some exit conditions
    if (!lexer->lookahead) {
      lexer->mark_end(lexer);
      return false;
    }

    lexer->result_symbol = STRING_SINGLE_QUOTED_CONTENT;
    advance(lexer);
    lexer->mark_end(lexer);

    return true;
  }

  // TODO: handle qqqSTRINGq; - this should throw error
  if (valid_symbols[START_DELIMITER]) {
    return parse_start_delimiter(scanner, lexer, START_DELIMITER);
  }

  if (valid_symbols[STRING_SINGLE_Q_QUOTED_CONTENT]) {
    return parse_delimited_and_interpolated_content(scanner, lexer, STRING_SINGLE_Q_QUOTED_CONTENT, END_DELIMITER, 0, 0);
  }

  if (valid_symbols[STRING_QQ_QUOTED_CONTENT]) {
    return parse_delimited_and_interpolated_content(scanner, lexer, STRING_QQ_QUOTED_CONTENT, END_DELIMITER, 1, 1);
  }

  if (valid_symbols[STRING_DOUBLE_QUOTED_CONTENT]) {
    if (lexer->lookahead == '"') {
      lexer->mark_end(lexer);
      advance(lexer);
      return false;
    }

    // oh boy! the interpolation
    if (lexer->lookahead == '$') {
      return handle_interpolation(scanner, lexer, STRING_DOUBLE_QUOTED_CONTENT);
    }
    // escape sequences, only basic support as of now
    if (lexer->lookahead == '\\') {
      return handle_escape_sequence(lexer, STRING_DOUBLE_QUOTED_CONTENT);
    }

    // some exit conditions
    if (!lexer->lookahead) {
      lexer->mark_end(lexer);
      return false;
    }

    lexer->result_symbol = STRING_DOUBLE_QUOTED_CONTENT;
    advance(lexer);
    lexer->mark_end(lexer);
    return true;
  }

  if (valid_symbols[START_DELIMITER_QW]) {
    return parse_start_delimiter(scanner, lexer, START_DELIMITER_QW);
  }

  if (valid_symbols[ELEMENT_IN_QW]) {
    run_over_spaces(lexer);

    if (lexer->lookahead == get_end_delimiter(scanner)) {
      lexer->result_symbol = END_DELIMITER_QW;
      clear_delimiter(scanner);
      advance(lexer);
      lexer->mark_end(lexer);
      return true;
    }

    // exit condition
    if (!lexer->lookahead) {
      lexer->mark_end(lexer);
      return false;
    }

    while (
        lexer->lookahead  // exit condition
        && lexer->lookahead != ' ' && lexer->lookahead != '\t' && lexer->lookahead != '\r' && lexer->lookahead != '\n' && lexer->lookahead != get_end_delimiter(scanner)) {
      lexer->result_symbol = ELEMENT_IN_QW;
      advance(lexer);
    }

    lexer->mark_end(lexer);
    return true;
  }

  // for // regex patterns
  if (valid_symbols[START_DELIMITER_SLASH]) {
    if (lexer->lookahead == '/') {
      return parse_start_delimiter(scanner, lexer, START_DELIMITER_SLASH);
    }
    else {
      lexer->mark_end(lexer);
      return false;
    }
  }

  // if (valid_symbols[START_DELIMITER_SLASH]) {
  //   return parse_start_delimiter(scan, lexer, START_DELIMITER_SLASH);
  // }

  if (valid_symbols[START_DELIMITER_REGEX]) {
    return parse_start_delimiter(scanner, lexer, START_DELIMITER_REGEX);
  }
  if (valid_symbols[REGEX_PATTERN]) {
    return parse_delimited_and_interpolated_content(scanner, lexer, REGEX_PATTERN, END_DELIMITER_REGEX, 1, 1);
  }

  if (valid_symbols[START_DELIMITER_SEARCH_REPLACE]) {
    return parse_start_delimiter(scanner, lexer, START_DELIMITER_SEARCH_REPLACE);
  }

  if (valid_symbols[SEARCH_REPLACE_CONTENT]) {
    if (lexer->lookahead == get_end_delimiter(scanner)) {
      return process_separator_delimiter(scanner, lexer, SEPARATOR_DELIMITER_SEARCH_REPLACE, END_DELIMITER_SEARCH_REPLACE);
    } else {
      // oh boy! the interpolation
      if (lexer->lookahead == '$') {
        return handle_interpolation(scanner, lexer, SEARCH_REPLACE_CONTENT);
      }
      // escape sequences, only basic support as of now
      if (lexer->lookahead == '\\') {
        return handle_escape_sequence(lexer, SEARCH_REPLACE_CONTENT);
      }

      // some exit conditions
      if (!lexer->lookahead) {
        lexer->mark_end(lexer);
        return false;
      }

      // handling nested delimiters qq { hello { from { the}}};
      if (lexer->lookahead == scanner->start_delimiter_char) {
        lexer->result_symbol = SEARCH_REPLACE_CONTENT;
        advance(lexer);
        return scan_nested_delimiters(scanner, lexer, SEARCH_REPLACE_CONTENT);
      }

      lexer->result_symbol = SEARCH_REPLACE_CONTENT;
      advance(lexer);
      return true;
    }
  }

  if (valid_symbols[START_DELIMITER_TRANSLITERATION]) {
    return parse_start_delimiter(scanner, lexer, START_DELIMITER_TRANSLITERATION);
  }
  if (valid_symbols[TRANSLITERATION_CONTENT]) {
    if (lexer->lookahead == get_end_delimiter(scanner)) {
      return process_separator_delimiter(scanner, lexer, SEPARATOR_DELIMITER_TRANSLITERATION, END_DELIMITER_TRANSLITERATION);
    }

    // exit condition
    if (!lexer->lookahead) {
      lexer->mark_end(lexer);
      return false;
    }

    // escape sequence
    if (lexer->lookahead == '\\') {
      lexer->result_symbol = TRANSLITERATION_CONTENT;
      advance(lexer);
      // self end delimiter
      if (lexer->lookahead == get_end_delimiter(scanner)) {
        advance(lexer);
      }

      lexer->mark_end(lexer);
      return true;
    }

    // handling nested delimiters qq { hello { from { the}}};
    if (lexer->lookahead == scanner->start_delimiter_char) {
      lexer->result_symbol = TRANSLITERATION_CONTENT;
      advance(lexer);
      return scan_nested_delimiters(scanner, lexer, TRANSLITERATION_CONTENT);
    }

    lexer->result_symbol = TRANSLITERATION_CONTENT;
    advance(lexer);
    lexer->mark_end(lexer);
    return true;
  }

  if (valid_symbols[HEREDOC_START_IDENTIFIER]) {
    lexer->result_symbol = HEREDOC_START_IDENTIFIER;

    return advance_word(scanner, lexer);
  }

  if (
      (valid_symbols[HEREDOC_CONTENT] || valid_symbols[IMAGINARY_HEREDOC_START])
      && scanner->pending_size != 0
  ) {
    if (lexer->lookahead == '\n' && !scanner->in_heredoc_body) {
      scanner->in_heredoc_body = true;

      lexer->result_symbol = IMAGINARY_HEREDOC_START;
      lexer->mark_end(lexer);
      return true;
    }
    if (!scanner->in_heredoc_body || !lexer->lookahead) return false;

    uint8_t flags = scanner->pending[2];
    if (flags & INTERPOLATE) {
      if (lexer->lookahead == '$') return false;
      if (lexer->lookahead == '\\') return handle_escape_sequence(lexer, HEREDOC_CONTENT);
    }
    if (lexer->lookahead == '\n') {
      skip(lexer);
      lexer->mark_end(lexer);
      if (flags & INDENT) run_with_spaces(lexer);
      return exit_if_heredoc_end_delimiter(scanner, lexer);
    }
    lexer->result_symbol = HEREDOC_CONTENT;
    // Every external token carries a snapshot of all pending names. Keep
    // ordinary body text together until the next possible token boundary.
    do {
      advance(lexer);
    } while (lexer->lookahead && lexer->lookahead != '\n' &&
             (!(flags & INTERPOLATE) || (lexer->lookahead != '$' && lexer->lookahead != '\\')));
    return true;
  }

  if (valid_symbols[POD_CONTENT]) {
    while (lexer->lookahead) {
      lexer->result_symbol = POD_CONTENT;

      // if it is =cut that marks the end of pod content
      // it should be newline with no spaces before
      if (lexer->lookahead == '\n') {
        lexer->advance(lexer, false);
        if (lexer->lookahead == '=') {
          lexer->advance(lexer, false);
          if (lexer->lookahead == 'c') {
            lexer->advance(lexer, false);
            if (lexer->lookahead == 'u') {
              lexer->advance(lexer, false);
              if (lexer->lookahead == 't') {
                lexer->advance(lexer, false);
                while(lexer->lookahead && lexer->lookahead != '\n') {
                  lexer->advance(lexer, false);
                }
                lexer->mark_end(lexer);
                return true;
              }
            }
          }
        }
      }
      else {
        lexer->advance(lexer, false);
      }
    }

    // or if it end of the file also, mark the end of pod content
    lexer->mark_end(lexer);
    return true;
  }

  if (valid_symbols[DATA_NOT_FOR_COMPILER]) {
    lexer->result_symbol = DATA_NOT_FOR_COMPILER;
    while(lexer->lookahead) {
      advance(lexer);
    }

    lexer->mark_end(lexer);
    return true;
  }
  if (valid_symbols[AUTOMATIC_SEMICOLON]) {
    for (;;) {
      if (lexer->lookahead == '}'|| !lexer->lookahead) {
        lexer->result_symbol = AUTOMATIC_SEMICOLON;
        lexer->mark_end(lexer);
        return true;
      }
      else if (lexer->lookahead == ';' || !iswspace(lexer->lookahead)) {
        return false;
      }
      else if (iswspace(lexer->lookahead)) {
        skip(lexer);
      }
    }
    

    return false;
  }

  return false;
}

static unsigned serialize(const Scanner *scanner, char *buffer) {
  if (!scanner->start_delimiter_char && !scanner->pending_size &&
      !scanner->is_separator_delimiter_parsed) return 0;

  memcpy(buffer, &scanner->start_delimiter_char, sizeof(int32_t));
  buffer[4] = scanner->is_separator_delimiter_parsed | (scanner->in_heredoc_body << 1);
  memcpy(buffer + SNAPSHOT_HEADER, scanner->pending, scanner->pending_size);
  return SNAPSHOT_HEADER + scanner->pending_size;
}

static void deserialize(Scanner *scanner, const char *buffer, unsigned length) {
  scanner->pending_size = 0;
  scanner->in_heredoc_body = false;
  clear_delimiter(scanner);
  if (length < SNAPSHOT_HEADER || length > TREE_SITTER_SERIALIZATION_BUFFER_SIZE) return;

  const uint8_t *records = (const uint8_t *)buffer + SNAPSHOT_HEADER;
  unsigned size = length - SNAPSHOT_HEADER;
  for (unsigned pos = 0; pos < size;) {
    if (size - pos < HEREDOC_HEADER) return;
    unsigned n = record_size(records + pos);
    if (n <= HEREDOC_HEADER || n > size - pos) return;
    pos += n;
  }

  memcpy(&scanner->start_delimiter_char, buffer, sizeof(int32_t));
  // The closing delimiter and whether it is paired follow from the opener.
  set_end_delimiter(scanner, scanner->start_delimiter_char);
  scanner->is_separator_delimiter_parsed = buffer[4] & 1;
  scanner->in_heredoc_body = size && (buffer[4] & 2);
  memcpy(scanner->pending, records, size);
  scanner->pending_size = size;
}

void *tree_sitter_perl_external_scanner_create() {
  return calloc(1, sizeof(Scanner));
}

unsigned tree_sitter_perl_external_scanner_serialize(
    void *payload,
    char *buffer) {
  Scanner *scanner = (Scanner *)payload;
  return serialize(scanner, buffer);
}

void tree_sitter_perl_external_scanner_deserialize(
    void *payload,
    const char *buffer,
    unsigned length) {
  Scanner *scanner = (Scanner *)payload;
  deserialize(scanner, buffer, length);
}

bool tree_sitter_perl_external_scanner_scan(
    void *payload,
    TSLexer *lexer,
    const bool *valid_symbols) {
  Scanner *scanner = (Scanner *)payload;
  return scan(scanner, lexer, valid_symbols);
}

void tree_sitter_perl_external_scanner_destroy(void *payload) {
  free(payload);
}

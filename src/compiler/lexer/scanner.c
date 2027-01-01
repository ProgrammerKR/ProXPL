// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include <stdio.h>
#include <string.h>

#include "common.h"
#include "scanner.h"

void initScanner(Scanner *scanner, const char *source) {
  scanner->start = source;
  scanner->current = source;
  scanner->line = 1;
  scanner->currentColumn = 1;
  scanner->startColumn = 1;
}

static bool isAlpha(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool isDigit(char c) { return c >= '0' && c <= '9'; }

static bool isAtEnd(Scanner *scanner) { return *scanner->current == '\0'; }

static char advance(Scanner *scanner) {
  scanner->current++;
  scanner->currentColumn++;
  return scanner->current[-1];
}

static char peek(Scanner *scanner) { return *scanner->current; }

static char peekNext(Scanner *scanner) {
  if (isAtEnd(scanner))
    return '\0';
  return scanner->current[1];
}

static bool match(Scanner *scanner, char expected) {
  if (isAtEnd(scanner))
    return false;
  if (*scanner->current != expected)
    return false;
  scanner->current++;
  scanner->currentColumn++;
  return true;
}

static bool skipWhitespace(Scanner *scanner) {
  for (;;) {
    char c = peek(scanner);
    switch (c) {
    case ' ':
    case '\r':
    case '\t':
      advance(scanner);
      break;
    case '\n':
      scanner->line++;
      advance(scanner);
      scanner->currentColumn = 1;
      break;
    case '/':
      if (peekNext(scanner) == '/') {
        // Line comment
        while (peek(scanner) != '\n' && !isAtEnd(scanner))
          advance(scanner);
      } else if (peekNext(scanner) == '*') {
        // Block comment
        advance(scanner); // consume /
        advance(scanner); // consume *
        while (!isAtEnd(scanner)) {
          if (peek(scanner) == '\n') {
            scanner->line++;
            scanner->currentColumn = 1;
          }
          if (peek(scanner) == '*' && peekNext(scanner) == '/') {
            advance(scanner); // consume *
            advance(scanner); // consume /
            break;
          }
          advance(scanner);
        }
        if (isAtEnd(scanner)) return true;
      } else {
        return false;
      }
      break;
    default:
      return false;
    }
  }
}

static Token makeToken(Scanner *scanner, PxTokenType type) {
  Token token;
  token.type = type;
  token.start = scanner->start;
  token.length = (int)(scanner->current - scanner->start);
  token.line = scanner->line;
  token.column = scanner->startColumn;
  return token;
}

static Token errorToken(Scanner *scanner, const char *message) {
  Token token;
  token.type = TOKEN_ERROR;
  token.start = message;
  token.length = (int)strlen(message);
  token.line = scanner->line;
  token.column = scanner->startColumn;
  return token;
}

static Token string(Scanner *scanner) {
  while (!isAtEnd(scanner)) {
    if (peek(scanner) == '"') break;
    
    if (peek(scanner) == '\\') {
        advance(scanner); // Consume backslash
        if (isAtEnd(scanner)) break;
        if (peek(scanner) == '\n') {
            scanner->line++;
            scanner->currentColumn = 1;
        }
        advance(scanner);
        continue; 
    }

    if (peek(scanner) == '\n') {
      scanner->line++;
      scanner->currentColumn = 1;
    }
    advance(scanner);
  }

  if (isAtEnd(scanner))
    return errorToken(scanner, "Unterminated string.");

  advance(scanner); // Closing quote
  return makeToken(scanner, TOKEN_STRING);
}

static Token templateString(Scanner *scanner) {
  while (!isAtEnd(scanner)) {
    if (peek(scanner) == '`') break;

    if (peek(scanner) == '\\') {
      advance(scanner); // Consume backslash
      if (isAtEnd(scanner)) break;
      if (peek(scanner) == '\n') {
        scanner->line++;
        scanner->currentColumn = 1;
      }
      advance(scanner);
      continue;
    }

    if (peek(scanner) == '\n') {
      scanner->line++;
      scanner->currentColumn = 1;
    }
    advance(scanner);
  }

  if (isAtEnd(scanner))
    return errorToken(scanner, "Unterminated template string.");

  advance(scanner); // Closing backtick
  return makeToken(scanner, TOKEN_TEMPLATE_STRING);
}

static Token number(Scanner *scanner) {
  while (isDigit(peek(scanner)))
    advance(scanner);

  // Look for fractional part
  if (peek(scanner) == '.' && isDigit(peekNext(scanner))) {
    advance(scanner); // Consume .
    while (isDigit(peek(scanner)))
      advance(scanner);
  }

  return makeToken(scanner, TOKEN_NUMBER);
}

static PxTokenType checkKeyword(Scanner *scanner, int start, int length,
                              const char *rest, PxTokenType type) {
  if (scanner->current - scanner->start == start + length &&
      memcmp(scanner->start + start, rest, length) == 0) {
    return type;
  }
  return TOKEN_IDENTIFIER;
}

static PxTokenType identifierType(Scanner *scanner) {
  switch (scanner->start[0]) {
  case 'a':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'b': return checkKeyword(scanner, 2, 6, "stract", TOKEN_ABSTRACT);
      case 'c':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
          case 't':
            if (scanner->current - scanner->start > 3) {
              switch(scanner->start[3]) {
              case 'i': return checkKeyword(scanner, 4, 4, "vate", TOKEN_ACTIVATE);
              case 'o': return checkKeyword(scanner, 4, 1, "r", TOKEN_ACTOR);
              }
            }
            break;
          }
        }
        break;
      case 'n': return checkKeyword(scanner, 2, 1, "d", TOKEN_AND);
      case 's':
        if (scanner->current - scanner->start == 2) return TOKEN_AS;
        return checkKeyword(scanner, 2, 3, "ync", TOKEN_ASYNC);
      case 'w': return checkKeyword(scanner, 2, 3, "ait", TOKEN_AWAIT);
      case 'f': return checkKeyword(scanner, 2, 3, "ter", TOKEN_AFTER);
      }
    }
    break;
  case 'A':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'c': return checkKeyword(scanner, 2, 4, "tion", TOKEN_UI_ACTION);
      case 'p': return checkKeyword(scanner, 2, 1, "p", TOKEN_UI_APP);
      case 's': return checkKeyword(scanner, 2, 3, "ide", TOKEN_UI_ASIDE);
      case 'u': return checkKeyword(scanner, 2, 3, "dio", TOKEN_UI_AUDIO);
      }
    }
    break;
  case 'F':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'o':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
          case 'o': return checkKeyword(scanner, 3, 3, "ter", TOKEN_UI_FOOTER);
          case 'r': return checkKeyword(scanner, 3, 1, "m", TOKEN_UI_FORM);
          }
        }
        break;
      }
    }
    break;
  case 'H': {
      size_t len = scanner->current - scanner->start;
      if (len == 2 && scanner->start[1] >= '1' && scanner->start[1] <= '3')
          return (PxTokenType)(TOKEN_UI_H1 + (scanner->start[1] - '1'));
      return checkKeyword(scanner, 1, 5, "eader", TOKEN_UI_HEADER);
  }
  case 'I':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'm': return checkKeyword(scanner, 2, 3, "age", TOKEN_UI_IMAGE);
      case 'c': return checkKeyword(scanner, 2, 2, "on", TOKEN_UI_ICON);
      case 't': return checkKeyword(scanner, 2, 2, "em", TOKEN_UI_ITEM);
      case 'n': return checkKeyword(scanner, 2, 3, "put", TOKEN_UI_INPUT);
      }
    }
    break;
  case 'b': return checkKeyword(scanner, 1, 4, "reak", TOKEN_BREAK);
  case 'B': return checkKeyword(scanner, 1, 5, "utton", TOKEN_UI_BUTTON);
  case 'c':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'a':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
          case 's': return checkKeyword(scanner, 3, 1, "e", TOKEN_CASE);
          case 't': return checkKeyword(scanner, 3, 2, "ch", TOKEN_CATCH);
          }
        }
        break;
      case 'h': return checkKeyword(scanner, 2, 5, "annel", TOKEN_CHANNEL);
      case 'l': return checkKeyword(scanner, 2, 3, "ass", TOKEN_CLASS);
      case 'o':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
          case 'm': return checkKeyword(scanner, 3, 5, "ptime", TOKEN_COMPTIME);
          case 'n':
            if (scanner->current - scanner->start > 3) {
              switch (scanner->start[3]) {
              case 's': return checkKeyword(scanner, 4, 1, "t", TOKEN_CONST);
              case 't':
                if (scanner->current - scanner->start > 4) {
                    if (scanner->current - scanner->start > 6 && scanner->start[4] == 'e' && scanner->start[5] == 'x' && scanner->start[6] == 't') {
                         return checkKeyword(scanner, 7, 0, "", TOKEN_CONTEXT);
                    }
                }
                return checkKeyword(scanner, 4, 4, "inue", TOKEN_CONTINUE);
              }
            }
            break;
          }
        }
        break;
      }
    }
    break;
  case 'C':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'o':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
          case 'n': return checkKeyword(scanner, 3, 6, "tainer", TOKEN_UI_CONTAINER);
          case 'd': return checkKeyword(scanner, 3, 1, "e", TOKEN_UI_CODE);
          }
        }
        break;
      case 'a': return checkKeyword(scanner, 2, 4, "nvas", TOKEN_UI_CANVAS);
      }
    }
    break;
  case 'd':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'a': return checkKeyword(scanner, 2, 5, "taset", TOKEN_DATASET);
      case 'e':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
            case 'c':
              if (scanner->current - scanner->start > 3 && scanner->start[3] == 'r')
                  return checkKeyword(scanner, 4, 3, "ypt", TOKEN_DECRYPT);
              return checkKeyword(scanner, 3, 2, "ay", TOKEN_DECAY);
            case 'f':
              if (scanner->current - scanner->start > 3) {
                switch (scanner->start[3]) {
                case 'a': return checkKeyword(scanner, 4, 3, "ult", TOKEN_DEFAULT);
                case 'e': return checkKeyword(scanner, 4, 1, "r", TOKEN_DEFER);
                }
              }
              break;
          }
        }
        break;
      case 'i': return checkKeyword(scanner, 2, 9, "stributed", TOKEN_DISTRIBUTED);
      case 'o': return checkKeyword(scanner, 2, 0, "", TOKEN_DO);
      }
    }
    break;
  case 'e':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 's': return checkKeyword(scanner, 2, 6, "calate", TOKEN_ESCALATE);
      case 'l': return checkKeyword(scanner, 2, 2, "se", TOKEN_ELSE);
      case 'n':
        if (scanner->current - scanner->start > 2) {
            switch (scanner->start[2]) {
                case 'c': return checkKeyword(scanner, 3, 4, "rypt", TOKEN_ENCRYPT);
                case 'u': return checkKeyword(scanner, 3, 1, "m", TOKEN_ENUM);
                case 't': return checkKeyword(scanner, 3, 4, "angle", TOKEN_ENTANGLE);
            }
        }
        return checkKeyword(scanner, 2, 2, "um", TOKEN_ENUM);
      case 'x':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
          case 'p': return checkKeyword(scanner, 3, 3, "ort", TOKEN_EXPORT);
          case 't':
            if (scanner->current - scanner->start > 3) {
                 switch(scanner->start[3]) {
                     case 'e': 
                         if (scanner->current - scanner->start > 4) {
                             switch(scanner->start[4]) {
                                 case 'r': return checkKeyword(scanner, 5, 1, "n", TOKEN_EXTERN);
                                 case 'n': return checkKeyword(scanner, 5, 2, "ds", TOKEN_EXTENDS);
                             }
                         }
                         break;
                 }
            }
            break;
          }
        }
        break;
      }
    }
    break;
  case 'g':
      if (scanner->current - scanner->start > 1) {
           switch(scanner->start[1]) {
               case 'p': return checkKeyword(scanner, 2, 1, "u", TOKEN_GPU);
           }
      }
      break;
  case 'f':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'a': return checkKeyword(scanner, 2, 3, "lse", TOKEN_FALSE);
      case 'i': return checkKeyword(scanner, 2, 5, "nally", TOKEN_FINALLY);
      case 'o': return checkKeyword(scanner, 2, 1, "r", TOKEN_FOR);
      case 'r': return checkKeyword(scanner, 2, 2, "om", TOKEN_FROM);
      case 'u': return checkKeyword(scanner, 2, 2, "nc", TOKEN_FUNC);
      }
    }
    break;
  case 'i':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'f': return checkKeyword(scanner, 2, 0, "", TOKEN_IF);
      case 'm':
        if (scanner->current - scanner->start > 3 &&
            scanner->start[2] == 'p' && scanner->start[3] == 'l')
            return checkKeyword(scanner, 4, 6, "ements", TOKEN_IMPLEMENTS);
        break;
      case 'n':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
          case 't':
            if (scanner->current - scanner->start > 3 && scanner->start[3] == 'e') {
                 if (scanner->current - scanner->start > 4) {
                     switch (scanner->start[4]) {
                         case 'r': return checkKeyword(scanner, 5, 4, "face", TOKEN_INTERFACE);
                         case 'n': return checkKeyword(scanner, 5, 1, "t", TOKEN_INTENT);
                     }
                 }
            }
            return TOKEN_IDENTIFIER; // 'int' or other 'int...' falls here
          case 'd': return checkKeyword(scanner, 2, 6, "entity", TOKEN_IDENTITY);
          default: return TOKEN_IDENTIFIER; // Anything starting with 'in' but not matching
          }
        }
        return checkKeyword(scanner, 1, 1, "n", TOKEN_IN);
      case 's': return checkKeyword(scanner, 2, 0, "", TOKEN_IS);
      }
    }
    break;
  case 'L':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'i':
        if (scanner->current - scanner->start > 2) {
            switch (scanner->start[2]) {
                case 'n': return checkKeyword(scanner, 3, 1, "k", TOKEN_UI_LINK);
                case 's': return checkKeyword(scanner, 3, 1, "t", TOKEN_UI_LIST);
            }
        }
        break;
      case 'a': return checkKeyword(scanner, 2, 3, "bel", TOKEN_UI_LABEL);
      }
    }
    break;
  case 'k':
      if (scanner->current - scanner->start > 1) {
           switch(scanner->start[1]) {
               case 'e': return checkKeyword(scanner, 2, 4, "rnel", TOKEN_KERNEL);
           }
      }
      break;
  case 'l':
    if (scanner->current - scanner->start > 1) {
        switch (scanner->start[1]) {
            case 'e': return checkKeyword(scanner, 2, 1, "t", TOKEN_LET);
            case 'a': return checkKeyword(scanner, 2, 3, "yer", TOKEN_LAYER);
        }
    }
    break;
  case 'm':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'a':
          return checkKeyword(scanner, 2, 3, "tch", TOKEN_MATCH);

      case 'o': return checkKeyword(scanner, 2, 3, "del", TOKEN_MODEL);
      case 'u':
          if (scanner->current - scanner->start > 2 && scanner->start[2] == 't')
              return checkKeyword(scanner, 3, 4, "able", TOKEN_MUTABLE);
          break;
      case 'e': return checkKeyword(scanner, 2, 5, "asure", TOKEN_MEASURE);
      }
    }
    break;
  case 'n':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'a': return checkKeyword(scanner, 2, 4, "tive", TOKEN_NATIVE);
      case 'e': return checkKeyword(scanner, 2, 1, "w", TOKEN_NEW);
      case 'o': return checkKeyword(scanner, 2, 2, "de", TOKEN_NODE);
      case 'u': return checkKeyword(scanner, 2, 2, "ll", TOKEN_NULL);
      }
    }
    break;
  case 'N': return checkKeyword(scanner, 1, 2, "av", TOKEN_UI_NAV);
  case 'o':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'r': return checkKeyword(scanner, 2, 0, "", TOKEN_OR);
      case 'p': return checkKeyword(scanner, 2, 6, "erator", TOKEN_OPERATOR);
      }
    }
    return TOKEN_IDENTIFIER;
  case 'O': return checkKeyword(scanner, 1, 5, "ption", TOKEN_UI_OPTION);
  case 'M': return checkKeyword(scanner, 1, 3, "ain", TOKEN_UI_MAIN);
  case 'p':
    if (scanner->current - scanner->start > 1) {
        switch (scanner->start[1]) {
            case 'a': return checkKeyword(scanner, 2, 5, "ckage", TOKEN_PACKAGE);
            case 'o': return checkKeyword(scanner, 2, 4, "licy", TOKEN_POLICY);
            case 'u':
              if (scanner->current - scanner->start > 2) {
                  switch (scanner->start[2]) {
                      case 'b': return checkKeyword(scanner, 3, 3, "lic", TOKEN_PUBLIC);
                      case 'r': return checkKeyword(scanner, 3, 1, "e", TOKEN_PURE);
                  }
              }
              break;
            case 'r':
              if (scanner->current - scanner->start > 2) {
                  switch(scanner->start[2]) {
                      case 'e': return checkKeyword(scanner, 3, 4, "dict", TOKEN_PREDICT);
                      case 'i': 
                        if (scanner->current - scanner->start > 3) {
                            switch(scanner->start[3]) {
                                case 'n': return checkKeyword(scanner, 4, 1, "t", TOKEN_PRINT);
                                case 'v': return checkKeyword(scanner, 4, 3, "ate", TOKEN_PRIVATE);
                            }
                        }
                        break;
                      case 'o': return checkKeyword(scanner, 3, 6, "tected", TOKEN_PROTECTED);
                  }
              }
              break;
        }
    }
    break;
  case 'q':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'u':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
          case 'a': return checkKeyword(scanner, 3, 4, "ntum", TOKEN_QUANTUM);
          case 'b': return checkKeyword(scanner, 3, 2, "it", TOKEN_QUBIT);
          }
        }
        break;
      }
    }
    break;
  case 'r':
    if (scanner->current - scanner->start > 1) {
        switch (scanner->start[1]) {
            case 'e':
                 if (scanner->current - scanner->start > 2) {
                     switch (scanner->start[2]) {
                         case 'c':
                             if (scanner->current - scanner->start > 3) {
                                 switch (scanner->start[3]) {
                                     case 'e': return checkKeyword(scanner, 4, 3, "ive", TOKEN_RECEIVE);
                                     case 'o': return checkKeyword(scanner, 4, 4, "very", TOKEN_RECOVERY);
                                 }
                             }
                             break;
                         case 's':
                             if (scanner->current - scanner->start > 3) {
                                 switch (scanner->start[3]) {
                                     case 'i': return checkKeyword(scanner, 4, 5, "lient", TOKEN_RESILIENT);
                                     case 'o': return checkKeyword(scanner, 4, 4, "lver", TOKEN_RESOLVER);
                                     case 't': return checkKeyword(scanner, 4, 3, "art", TOKEN_RESTART);
                                 }
                             }
                             break;
                           case 't': return checkKeyword(scanner, 3, 3, "urn", TOKEN_RETURN);
                     }
                 }
                 return checkKeyword(scanner, 2, 5, "plica", TOKEN_REPLICA);
            case 'o': return checkKeyword(scanner, 2, 6, "llback", TOKEN_ROLLBACK);
        }
    }
    break;
  case 's':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'a': return checkKeyword(scanner, 2, 6, "nitize", TOKEN_SANITIZE);
      case 't':
          if (scanner->current - scanner->start > 2) {
              switch (scanner->start[2]) {
                  case 'a': return checkKeyword(scanner, 3, 3, "tic", TOKEN_STATIC);
                  case 'r': return checkKeyword(scanner, 3, 3, "uct", TOKEN_STRUCT);
              }
          }
          break;
      case 'u':
          if (scanner->current - scanner->start > 2 && scanner->start[2] == 'p') {
              int len = (int)(scanner->current - scanner->start);
              if (len == 9) return checkKeyword(scanner, 2, 7, "perpose", TOKEN_SUPERPOSE);
              if (len == 5) return checkKeyword(scanner, 2, 3, "per", TOKEN_SUPER);
          }
          break;
      case 'p': return checkKeyword(scanner, 2, 3, "awn", TOKEN_SPAWN);
      case 'y': return checkKeyword(scanner, 2, 2, "nc", TOKEN_SYNC);
      case 'w': return checkKeyword(scanner, 2, 4, "itch", TOKEN_SWITCH);
      }
    }
    break;
  case 'P':
    // Bare `P` is the paragraph component tag; `Pre` is TOKEN_UI_PRE.
    if (scanner->current - scanner->start == 1) return TOKEN_UI_P;
    return checkKeyword(scanner, 1, 2, "re", TOKEN_UI_PRE);
  case 'S':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 't': return checkKeyword(scanner, 2, 3, "ate", TOKEN_UI_STATE);
      case 'T': return checkKeyword(scanner, 2, 3, "YLE", TOKEN_UI_STYLE);
      case 'e':
        if (scanner->current - scanner->start > 2) {
          if (scanner->start[2] == 'c') return checkKeyword(scanner, 3, 4, "tion", TOKEN_UI_SECTION);
          if (scanner->start[2] == 'l') return checkKeyword(scanner, 3, 3, "ect", TOKEN_UI_SELECT);
        }
        break;
      }
    }
    break;
  case 't':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'a':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
          case 'i': return checkKeyword(scanner, 3, 4, "nted", TOKEN_TAINTED);
          case 's': return checkKeyword(scanner, 3, 1, "k", TOKEN_TASK);
          }
        }
        break;
      case 'e':
          if (scanner->current - scanner->start > 2) {
              if (scanner->start[2] == 'm') return checkKeyword(scanner, 3, 5, "poral", TOKEN_TEMPORAL);
              if (scanner->start[2] == 'n') return checkKeyword(scanner, 3, 3, "sor", TOKEN_TENSOR);
          }
          break;
      case 'h':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
          case 'i': return checkKeyword(scanner, 3, 1, "s", TOKEN_THIS);
          case 'r': return checkKeyword(scanner, 3, 2, "ow", TOKEN_THROW);
          }
        }
        break;
      case 'r':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
          case 'u': return checkKeyword(scanner, 3, 1, "e", TOKEN_TRUE);
          case 'a':
              if (scanner->current - scanner->start > 3 && scanner->start[3] == 'i') {
                  if (scanner->current - scanner->start > 4) {
                      if (scanner->start[4] == 'n') return checkKeyword(scanner, 5, 0, "", TOKEN_TRAIN);
                      if (scanner->start[4] == 't') return checkKeyword(scanner, 5, 0, "", TOKEN_TRAIT);
                  }
              }
              break;
          case 'y': return checkKeyword(scanner, 3, 0, "", TOKEN_TRY);
          }
        }
        break;
      case 'y':
          if (scanner->current - scanner->start > 2 && scanner->start[2] == 'p') {
              if (scanner->current - scanner->start > 3 && scanner->start[3] == 'e') {
                  if (scanner->current - scanner->start == 4) return TOKEN_TYPE_KW;
                  return checkKeyword(scanner, 4, 2, "of", TOKEN_TYPEOF);
              }
          }
          break;
      }
    }
    break;
  case 'T':
    if (scanner->current - scanner->start > 1) {
      switch (scanner->start[1]) {
      case 'e':
        if (scanner->current - scanner->start > 2) {
          switch (scanner->start[2]) {
          case 'x': return checkKeyword(scanner, 3, 1, "t", TOKEN_UI_TEXT);
          }
        }
        break;
      case 'a': return checkKeyword(scanner, 2, 3, "ble", TOKEN_UI_TABLE);
      case 'h': {
        int len = (int)(scanner->current - scanner->start);
        if (len == 5 && scanner->start[2] == 'e' && scanner->start[3] == 'a' && scanner->start[4] == 'd')
            return TOKEN_UI_THEAD;
        if (len == 2) return TOKEN_UI_TH;
        return TOKEN_IDENTIFIER;
      }
      case 'b': return checkKeyword(scanner, 2, 3, "ody", TOKEN_UI_TBODY);
      case 'r': return checkKeyword(scanner, 2, 0, "", TOKEN_UI_TR);
      case 'd': return checkKeyword(scanner, 2, 0, "", TOKEN_UI_TD);
      }
    }
    break;
  case 'u': return checkKeyword(scanner, 1, 2, "se", TOKEN_USE);
  case 'v':
    if (scanner->current - scanner->start > 1) {
         switch(scanner->start[1]) {
             case 'a': return checkKeyword(scanner, 2, 1, "r", TOKEN_VAR);
             case 'e': return checkKeyword(scanner, 2, 4, "rify", TOKEN_VERIFY);
             case 'o': return checkKeyword(scanner, 2, 2, "id", TOKEN_VOID);
         }
    }
    break;
  case 'V': return checkKeyword(scanner, 1, 4, "ideo", TOKEN_UI_VIDEO);
  case 'w': return checkKeyword(scanner, 1, 4, "hile", TOKEN_WHILE);
  case 'W': return checkKeyword(scanner, 1, 5, "indow", TOKEN_UI_WINDOW);
  }
  return TOKEN_IDENTIFIER;
}

static Token identifier(Scanner *scanner) {
  while (isAlpha(peek(scanner)) || isDigit(peek(scanner)))
    advance(scanner);
  return makeToken(scanner, identifierType(scanner));
}

Token scanToken(Scanner *scanner) {
  if (skipWhitespace(scanner)) return errorToken(scanner, "Unterminated block comment.");
  scanner->start = scanner->current;
  scanner->startColumn = scanner->currentColumn;

  if (isAtEnd(scanner))
    return makeToken(scanner, TOKEN_EOF);

  char c = advance(scanner);

  if (isAlpha(c))
    return identifier(scanner);
  if (isDigit(c))
    return number(scanner);

  switch (c) {
  case '(':
    return makeToken(scanner, TOKEN_LEFT_PAREN);
  case ')':
    return makeToken(scanner, TOKEN_RIGHT_PAREN);
  case '{':
    return makeToken(scanner, TOKEN_LEFT_BRACE);
  case '}':
    return makeToken(scanner, TOKEN_RIGHT_BRACE);
  case '[':
    return makeToken(scanner, TOKEN_LEFT_BRACKET);
  case ']':
    return makeToken(scanner, TOKEN_RIGHT_BRACKET);
  case ';':
    return makeToken(scanner, TOKEN_SEMICOLON);
  case ',':
    return makeToken(scanner, TOKEN_COMMA);
  case '~':
    return makeToken(scanner, TOKEN_TILDE);
  case '?':
    if (match(scanner, '.'))
      return makeToken(scanner, TOKEN_QUESTION_DOT);
    if (match(scanner, '?'))
      return makeToken(scanner, TOKEN_QUESTION_QUESTION);
    return makeToken(scanner, TOKEN_QUESTION);
  case ':':
    return makeToken(scanner, TOKEN_COLON);
  case '.':
    return match(scanner, '.') ? makeToken(scanner, TOKEN_DOT_DOT)
                               : makeToken(scanner, TOKEN_DOT);
  case '-':
    if (match(scanner, '-'))
      return makeToken(scanner, TOKEN_MINUS_MINUS);
    if (match(scanner, '='))
      return makeToken(scanner, TOKEN_MINUS_EQUAL);
    if (match(scanner, '>'))
      return makeToken(scanner, TOKEN_ARROW); // `->` return annotation
    return makeToken(scanner, TOKEN_MINUS);
  case '+':
    if (match(scanner, '+'))
      return makeToken(scanner, TOKEN_PLUS_PLUS);
    if (match(scanner, '='))
      return makeToken(scanner, TOKEN_PLUS_EQUAL);
    return makeToken(scanner, TOKEN_PLUS);
  case '/':
    return match(scanner, '=') ? makeToken(scanner, TOKEN_SLASH_EQUAL)
                               : makeToken(scanner, TOKEN_SLASH);
  case '*':
    if (match(scanner, '*')) {
      return match(scanner, '=') ? makeToken(scanner, TOKEN_STAR_STAR_EQUAL)
                                 : makeToken(scanner, TOKEN_STAR_STAR);
    }
    return match(scanner, '=') ? makeToken(scanner, TOKEN_STAR_EQUAL)
                               : makeToken(scanner, TOKEN_STAR);
  case '%':
    return match(scanner, '=') ? makeToken(scanner, TOKEN_PERCENT_EQUAL)
                               : makeToken(scanner, TOKEN_PERCENT);
  case '!':
    return match(scanner, '=') ? makeToken(scanner, TOKEN_BANG_EQUAL)
                               : makeToken(scanner, TOKEN_BANG);
  case '=':
    if (match(scanner, '='))
      return makeToken(scanner, TOKEN_EQUAL_EQUAL);
    if (match(scanner, '>'))
      return makeToken(scanner, TOKEN_ARROW);
    return makeToken(scanner, TOKEN_EQUAL);
  case '<':
    if (match(scanner, '<')) {
      return match(scanner, '=') ? makeToken(scanner, TOKEN_LESS_LESS_EQUAL)
                                 : makeToken(scanner, TOKEN_LESS_LESS);
    }
    return match(scanner, '=') ? makeToken(scanner, TOKEN_LESS_EQUAL)
                               : makeToken(scanner, TOKEN_LESS);
  case '>':
    if (match(scanner, '>')) {
      return match(scanner, '=')
                 ? makeToken(scanner, TOKEN_GREATER_GREATER_EQUAL)
                 : makeToken(scanner, TOKEN_GREATER_GREATER);
    }
    return match(scanner, '=') ? makeToken(scanner, TOKEN_GREATER_EQUAL)
                               : makeToken(scanner, TOKEN_GREATER);
  case '&':
    if (match(scanner, '&'))
      return makeToken(scanner, TOKEN_AMPERSAND_AMPERSAND);
    return match(scanner, '=') ? makeToken(scanner, TOKEN_AMPERSAND_EQUAL)
                               : makeToken(scanner, TOKEN_AMPERSAND);
  case '|':
    if (match(scanner, '|'))
      return makeToken(scanner, TOKEN_PIPE_PIPE);
    return match(scanner, '=') ? makeToken(scanner, TOKEN_PIPE_EQUAL)
                               : makeToken(scanner, TOKEN_PIPE);
  case '^':
    return match(scanner, '=') ? makeToken(scanner, TOKEN_CARET_EQUAL)
                               : makeToken(scanner, TOKEN_CARET);
  case '"':
    return string(scanner);
  case '`':
    return templateString(scanner);
  case '@':
    return makeToken(scanner, TOKEN_AT);
  }

  return errorToken(scanner, "Unexpected character.");
}
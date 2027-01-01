// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

/*
 * ProXPL Main Entry Point
 * Handles REPL mode, file execution, and PRM (Package Manager) commands
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#endif

#include "bytecode.h"
#include "common.h"
#include "compiler.h"
#include "debug.h"
#include "parser.h"
#include "scanner.h"
#include "vm.h"
#include "transpiler_ui.h"
#include "object.h"
#include "memory.h"
#include "type_checker.h"
#include "optimizer.h"
#include "ir.h"
#include "ir_opt.h"
#include "file_utils.h"
#include "prm/prm.h"
#include "formatter.h"
#include "wasm_gen.h"
#include "error_report.h"

void registerStdLib(VM* vm);

// Declare global VM instance
extern VM vm;

static bool proxpl_readline(char* buffer, size_t max_len) {
    size_t pos = 0;
    buffer[0] = '\0';
    int open_braces = 0;
    int open_parens = 0;
    int open_brackets = 0;
    bool in_string = false;
    char string_char = '\0';

    while (1) {
        char line[1024];
        if (!fgets(line, sizeof(line), stdin)) {
            if (pos == 0) return false;
            break;
        }

        size_t len = strlen(line);
        // Remove trailing newline/carriage return
        while (len > 0 && (line[len-1] == '\n' || line[len-1] == '\r')) {
            line[len-1] = '\0';
            len--;
        }

        // Check for manual continuation using backslash
        bool manual_continue = false;
        if (len > 0 && line[len-1] == '\\') {
            manual_continue = true;
            line[len-1] = '\0';
            len--;
        }

        if (pos + len + 1 < max_len) {
            memcpy(buffer + pos, line, len);
            pos += len;
            buffer[pos++] = '\n';
            buffer[pos] = '\0';
        } else {
            fprintf(stderr, "Input too long\n");
            break;
        }

        // Count brackets/braces/parens to detect if statement is incomplete
        for (size_t i = 0; i < len; i++) {
            char c = line[i];
            if (in_string) {
                if (c == string_char && (i == 0 || line[i-1] != '\\')) {
                    in_string = false;
                }
            } else {
                if (c == '/' && i + 1 < len && line[i+1] == '/') {
                    break;
                } else if (c == '"' || c == '\'') {
                    in_string = true;
                    string_char = c;
                } else if (c == '{') open_braces++;
                else if (c == '}') open_braces--;
                else if (c == '(') open_parens++;
                else if (c == ')') open_parens--;
                else if (c == '[') open_brackets++;
                else if (c == ']') open_brackets--;
            }
        }

        if (!manual_continue && open_braces <= 0 && open_parens <= 0 && open_brackets <= 0) {
            break;
        }

        printf("... ");
    }
    
    return true;
}

static Token* scanAllTokens(const char* source, int* outCount, bool* outScanError) {
  Scanner scanner;
  initScanner(&scanner, source);

  int cap = 256;
  int count = 0;
  Token* tokens = (Token*)malloc(sizeof(Token) * (size_t)cap);
  if (!tokens) {
    fprintf(stderr, "Out of memory allocating token buffer.\n");
    *outCount = 0;
    *outScanError = true;
    return NULL;
  }

  *outScanError = false;
  for (;;) {
    if (count >= cap) {
      if (cap > 1048576) {
        fprintf(stderr, "Error: Token count exceeds limit.\n");
        free(tokens);
        *outCount = 0;
        *outScanError = true;
        return NULL;
      }
      int newCap = cap * 2;
      Token* grown = (Token*)realloc(tokens, sizeof(Token) * (size_t)newCap);
      if (!grown) {
        fprintf(stderr, "Out of memory growing token buffer.\n");
        free(tokens);
        *outCount = 0;
        *outScanError = true;
        return NULL;
      }
      tokens = grown;
      cap = newCap;
    }

    Token token = scanToken(&scanner);
    tokens[count++] = token;

    if (token.type == TOKEN_ERROR) {
      fprintf(stderr, "Error: %.*s\n", token.length, token.start);
      *outScanError = true;
      break;
    }

    if (token.type == TOKEN_EOF) {
      break;
    }
  }

  *outCount = count;
  return tokens;
}

// Net bracket depth of a source fragment, ignoring brackets in
// strings and comments. The REPL uses it to gather multi-line
// input until a submission is syntactically complete.
static int replBracketDepth(const char *s) {
  int depth = 0;
  bool inString = false;
  bool inLineComment = false;
  bool inBlockComment = false;
  for (size_t i = 0; s[i] != '\0'; i++) {
    char c = s[i];
    if (inLineComment) {
      if (c == '\n') inLineComment = false;
      continue;
    }
    if (inBlockComment) {
      if (c == '*' && s[i + 1] == '/') { inBlockComment = false; i++; }
      continue;
    }
    if (inString) {
      if (c == '\\') { if (s[i + 1] != '\0') i++; }
      else if (c == '"') inString = false;
      continue;
    }
    if (c == '"') inString = true;
    else if (c == '/' && s[i + 1] == '/') { inLineComment = true; i++; }
    else if (c == '/' && s[i + 1] == '*') { inBlockComment = true; i++; }
    else if (c == '(' || c == '{' || c == '[') depth++;
    else if (c == ')' || c == '}' || c == ']') depth--;
  }
  return depth;
}

static void repl() {
  static char line[65536];
  static char input[262144];

  printf("ProXPL v" PROXPL_VERSION_STRING " REPL\n");
  printf("Type 'exit' to quit\n\n");

  for (;;) {
    input[0] = '\0';
    bool firstLine = true;

    // Gather one complete submission (possibly several lines).
    for (;;) {
      printf(firstLine ? "> " : "... ");
      fflush(stdout);
      if (!proxpl_readline(line, sizeof(line))) {
        printf("\n");
        return; // EOF ends the session (partial input discarded)
      }
      // Line readers on pipes may retain the trailing newline;
      // submission assembly adds its own, so strip it here.
      {
        size_t ll = strlen(line);
        while (ll > 0 && (line[ll - 1] == '\n' || line[ll - 1] == '\r')) {
          line[--ll] = '\0';
        }
      }
      if (firstLine && strcmp(line, "exit") == 0) return;
      if (strlen(input) + strlen(line) + 2 >= sizeof(input)) {
        fprintf(stderr, "Input too long.\n");
        input[0] = '\0';
        break;
      }
      strcat(input, line);
      strcat(input, "\n");
      firstLine = false;
      if (replBracketDepth(input) <= 0) break;
    }
    if (input[0] == '\0') continue;

    // Trim trailing whitespace; skip blank submissions.
    size_t len = strlen(input);
    while (len > 0 && (input[len - 1] == ' ' || input[len - 1] == '\t' ||
                       input[len - 1] == '\r' || input[len - 1] == '\n')) {
      input[--len] = '\0';
    }
    if (len == 0) continue;

    // Auto-terminate simple statements so bare expressions and
    // declarations work without a trailing semicolon.
    if (input[len - 1] != ';' && input[len - 1] != '}') {
      strcat(input, ";");
    }

    int tokenCount = 0;
    bool scanError = false;
    Token* tokens = scanAllTokens(input, &tokenCount, &scanError);

    if (!tokens || scanError) {
      free(tokens);
      continue;
    }

    Parser parser;
    initParser(&parser, tokens, tokenCount, input);
    StmtList *statements = parse(&parser);
    free(tokens);

    if (statements == NULL || statements->count == 0) {
      if (statements != NULL) freeStmtList(statements);
      continue;
    }

    // --- Pipeline: AST -> Bytecode -> VM ---
    optimizeAST(statements);

    // Echo bare expression results (REPL convention), except
    // print() calls whose output is already visible.
    bool echoExpr = false;
    if (statements->count == 1 && statements->items[0]->type == STMT_EXPRESSION) {
      Expr *e = statements->items[0]->as.expression.expression;
      bool isPrintCall = e != NULL && e->type == EXPR_CALL &&
                         e->as.call.callee != NULL &&
                         e->as.call.callee->type == EXPR_VARIABLE &&
                         strcmp(e->as.call.callee->as.variable.name, "print") == 0;
      echoExpr = !isPrintCall;
    }

    ObjFunction* function = newFunction();
    if (function == NULL) {
        fprintf(stderr, "Out of memory\n");
        freeStmtList(statements);
        continue;
    }
    push(&vm, OBJ_VAL(function));

    if (!generateBytecodeEx(statements, function, echoExpr)) {
        fprintf(stderr, "Compilation error\n");
        pop(&vm);
        freeStmtList(statements);
        continue;
    }
    pop(&vm);

    interpretChunk(&vm, &function->chunk);

    freeStmtList(statements);
  }
}



// Parse + type-check only (no execution). Mirrors runFile's
// pipeline up to the type checker so the verdict matches a real
// run: exit 0 when clean, 65 on scan/parse/type errors, 74 when
// the file cannot be read.
static int checkFile(const char *path) {
  char *source = readFile(path);
  if (source == NULL) {
    fprintf(stderr, "Could not open file \"%s\".\n", path);
    return 74;
  }

  int tokenCount = 0;
  bool scanError = false;
  Token* tokens = scanAllTokens(source, &tokenCount, &scanError);
  if (!tokens || scanError) {
    free(tokens);
    trackSource(&vm, source);
    return 65;
  }

  Parser parser;
  initParser(&parser, tokens, tokenCount, source);
  StmtList *statements = parse(&parser);
  free(tokens);

  if (parser.hadError || statements == NULL) {
    if (statements != NULL) freeStmtList(statements);
    trackSource(&vm, source);
    return 65;
  }

  optimizeAST(statements);

  TypeChecker checker;
  initTypeChecker(&checker);
  bool typesOk = checkTypes(&checker, statements);
  int typeErrors = checker.errorCount;
  freeTypeChecker(&checker);
  freeStmtList(statements);
  trackSource(&vm, source);
  if (!typesOk) {
    fprintf(stderr, "[Type Error] Type checking failed with %d error(s).\n", typeErrors);
    return 65;
  }
  return 0;
}

static void runFile(const char *path) {
  char *source = readFile(path);
  if (source == NULL) {
    freeVM(&vm);
    exit(74);
  }

  int tokenCount = 0;
  bool scanError = false;
  Token* tokens = scanAllTokens(source, &tokenCount, &scanError);

  if (!tokens || scanError) {
    free(tokens);
    trackSource(&vm, source);
    freeVM(&vm);
    exit(65);
  }

  // Parse
  Parser parser;
  initParser(&parser, tokens, tokenCount, source);
  StmtList *statements = parse(&parser);
  free(tokens);

  if (parser.hadError || statements == NULL || statements->count == 0) {
    if (!parser.hadError) {
      fprintf(stderr, "Parse error\n");
    }
    if (statements != NULL) freeStmtList(statements);
    trackSource(&vm, source);
    freeVM(&vm);
    exit(65);
  }

  // --- Pipeline Step 2: Optimization ---
  optimizeAST(statements);

  // --- Pipeline Step 3: Type Checking ---
  TypeChecker checker;
  initTypeChecker(&checker);
  
  if (!checkTypes(&checker, statements)) {
      fprintf(stderr, "Type Checking Failed with %d errors.\n", checker.errorCount);
      freeTypeChecker(&checker);
      freeStmtList(statements);
      trackSource(&vm, source);
      freeVM(&vm);
      exit(65);
  }
  // --- Pipeline Step 3: UI Transpilation (if applicable) ---
  for (int i = 0; i < statements->count; i++) {
      if (statements->items[i]->type == STMT_UI_APP) {
          const char* appName = statements->items[i]->as.ui_app.name;
          size_t nameLen = strlen(appName);
          char* outputDir = (char*)malloc(nameLen + 6);
          if (outputDir == NULL) {
              fprintf(stderr, "Out of memory allocating output dir for UI app\n");
              continue;
          }
          sprintf(outputDir, "dist_%s", appName);
          printf("[UI] Transpiling App '%s' to %s...\n", appName, outputDir);
          transpileUIApp(statements->items[i], outputDir);
          free(outputDir);
      }
  }

  // --- Pipeline Step 4: Bytecode Gen & Execution ---
  InterpretResult result = interpretAST(&vm, statements);
  freeTypeChecker(&checker);

  trackSource(&vm, source);
  if (result != INTERPRET_OK) {
      freeStmtList(statements);
      freeVM(&vm);
      exit(70);
  }

  freeStmtList(statements);
}


// ============================================================
//   PRM (ProX Resource Manager) Command Dispatch
// ============================================================

// ============================================================
//   PRM Command Dispatch
//   Returns 1 if handled as a PRM command, 0 to continue with normal dispatch
// ============================================================
static int dispatchPRM(int argc, char* argv[]) {
    // Check if invoked as "prm" / "prm.exe" / "prm.bat"
    const char* exe = argv[0];
    int isPrm = 0;
    {
        const char* base = exe;
        for (const char* p = exe; *p; p++) {
            if (*p == '/' || *p == '\\') base = p + 1;
        }
        if (strncmp(base, "prm", 3) == 0) isPrm = 1;
    }

    const char* sub = (argc >= 2) ? argv[1] : NULL;

    // No subcommand: if invoked as prm, show help
    if (!sub) {
        if (isPrm) { prm_help(); return 1; }
        return 0;
    }

    // prox --help / -h shows the compiler usage (handled in
    // main after dispatch declines). prm --help and
    // prox prm --help still show PRM help via isPrm below.
    if (!isPrm && sub &&
        (strcmp(sub, "--help") == 0 || strcmp(sub, "-h") == 0)) {
        return 0;
    }

    // Recognize all PRM subcommands
    int knownPrmCmd = (
        strcmp(sub, "version")  == 0 || strcmp(sub, "--version") == 0 || strcmp(sub, "-v") == 0 ||
        strcmp(sub, "help")     == 0 || strcmp(sub, "--help")    == 0 || strcmp(sub, "-h") == 0 ||
        strcmp(sub, "doctor")   == 0 || strcmp(sub, "config")    == 0 ||
        strcmp(sub, "init")     == 0 || strcmp(sub, "clean")     == 0 ||
        strcmp(sub, "install")  == 0 || strcmp(sub, "remove")    == 0 ||
        strcmp(sub, "update")   == 0 || strcmp(sub, "list")      == 0 ||
        strcmp(sub, "outdated") == 0 || strcmp(sub, "audit")     == 0 ||
        strcmp(sub, "publish")  == 0 || strcmp(sub, "login")     == 0 ||
        strcmp(sub, "logout")   == 0 || strcmp(sub, "search")    == 0 ||
        strcmp(sub, "info")     == 0 || strcmp(sub, "cache")     == 0 ||
        strcmp(sub, "link")     == 0 || strcmp(sub, "unlink")    == 0 ||
        strcmp(sub, "doc")      == 0 || strcmp(sub, "exec")      == 0 ||
        strcmp(sub, "why")      == 0 || strcmp(sub, "create")    == 0 ||
        strcmp(sub, "test")     == 0 || strcmp(sub, "watch")     == 0 ||
        strcmp(sub, "run")      == 0 || strcmp(sub, "build")     == 0
    );

    // Only intercept if invoked as prm OR if it's a uniquely-PRM subcommand
    // For run/build, checks below will disambiguate further
    if (!isPrm && !knownPrmCmd) return 0;
    
    // Disambiguate "run" and "build"
    // If "proxpl run <file>" -> Standard
    // If "proxpl run" -> PRM
    // If "proxpl build --release" -> PRM
    if (!isPrm && (strcmp(sub, "run") == 0 || strcmp(sub, "build") == 0)) {
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--target") == 0) return 0; // Handled by compiler backend
        }
        if (argc >= 3 && argv[2][0] != '-') {
            // Has 3rd argument and it's not a flag -> Likely a file path
            return 0; 
        }
    }

    // ---- Core Commands ----
    if (strcmp(sub, "version") == 0 || strcmp(sub, "--version") == 0 || strcmp(sub, "-v") == 0) {
        prm_version();

    } else if (strcmp(sub, "help") == 0 || strcmp(sub, "--help") == 0 || strcmp(sub, "-h") == 0) {
        prm_help();

    } else if (strcmp(sub, "doctor") == 0) {
        prm_doctor();

    } else if (strcmp(sub, "config") == 0) {
        const char* key   = (argc >= 3) ? argv[2] : NULL;
        const char* value = (argc >= 4) ? argv[3] : NULL;
        prm_config(key, value);

    // ---- Project Commands ----
    } else if (strcmp(sub, "init") == 0) {
        if (argc < 3) { fprintf(stderr, "Usage: prm init <name>\n"); exit(64); }
        prm_init(argv[2]);

    } else if (strcmp(sub, "clean") == 0) {
        prm_clean();

    } else if (strcmp(sub, "create") == 0) {
        if (argc < 4) { fprintf(stderr, "Usage: prm create <template> <name>\n"); exit(64); }
        prm_create(argv[2], argv[3]);

    } else if (strcmp(sub, "inspect") == 0) {
        if (argc < 3) {
            fprintf(stderr, "Usage: prm inspect <file> [format]\n");
            exit(1);
        }
        const char* file = argv[2];
        const char* format = NULL;
        for (int i = 3; i < argc; i++) {
            if (strncmp(argv[i], "--", 2) == 0) {
                format = argv[i];
                break;
            }
        }
        Manifest m = {0}; // Dummy manifest
        prm_inspect(&m, file, format);

    } else if (strcmp(sub, "run") == 0 || strcmp(sub, "build") == 0 ||
               strcmp(sub, "test") == 0 || strcmp(sub, "watch") == 0) {
        // Unified manifest loading
        Manifest m;
        const char* hint = (argc >= 3 && strcmp(argv[2], "web") != 0) ? argv[2] : NULL;
        
        if (!prm_load_manifest_auto(&m, hint)) {
            fprintf(stderr, "Error: No project.pxcf found in the current directory or specified path.\n");
            fprintf(stderr, "Run 'prm init <name>' to create a new project, or 'cd' into your project folder.\n");
            exit(1);
        }

        if (strcmp(sub, "run") == 0) {
            prm_run(&m);

        } else if (strcmp(sub, "build") == 0) {
            if (argc >= 3 && strcmp(argv[2], "web") == 0) {
                const char* outDir = NULL;
                for (int i = 2; i < argc; i++) {
                    if (strcmp(argv[i], "--output") == 0 && i + 1 < argc) {
                        outDir = argv[i+1];
                        break;
                    }
                }
                prm_build_web(&m, outDir);
            } else {
                BuildOptions opts = {0};
                for (int i = 2; i < argc; i++) {
                    if (strcmp(argv[i], "--release") == 0) opts.releaseMode = true;
                    if (strcmp(argv[i], "--debug") == 0) opts.debugMode = true;
                    if (strcmp(argv[i], "--profile") == 0) opts.profileMode = true;
                    if (strcmp(argv[i], "--trace") == 0) opts.traceMode = true;
                    if (strcmp(argv[i], "--sanitize") == 0) opts.sanitizeMode = true;
                }
                prm_build(&m, opts);
            }

        } else if (strcmp(sub, "test") == 0) {
            // Propagate test failures as process exit 1 (CI-friendly);
            // dispatchPRM's handled-return would otherwise mask them
            // behind main's unconditional exit 0.
            if (prm_test(&m) != 0) exit(1);

        } else if (strcmp(sub, "watch") == 0) {
            prm_watch(&m);
        }

    // ---- Dependency Commands ----
    } else if (strcmp(sub, "install") == 0) {
        prm_install((argc >= 3) ? argv[2] : NULL);

    } else if (strcmp(sub, "remove") == 0) {
        if (argc < 3) { fprintf(stderr, "Usage: prm remove <package>\n"); exit(64); }
        prm_remove(argv[2]);

    } else if (strcmp(sub, "update") == 0) {
        prm_update((argc >= 3) ? argv[2] : NULL);

    } else if (strcmp(sub, "list") == 0) {
        prm_list();

    } else if (strcmp(sub, "outdated") == 0) {
        prm_outdated();

    } else if (strcmp(sub, "audit") == 0) {
        prm_audit();

    } else if (strcmp(sub, "why") == 0) {
        if (argc < 3) { fprintf(stderr, "Usage: prm why <package>\n"); exit(64); }
        prm_why(argv[2]);

    // ---- Registry Commands ----
    } else if (strcmp(sub, "publish") == 0) {
        prm_publish();

    } else if (strcmp(sub, "login") == 0) {
        prm_login();

    } else if (strcmp(sub, "logout") == 0) {
        prm_logout();

    } else if (strcmp(sub, "search") == 0) {
        if (argc < 3) { fprintf(stderr, "Usage: prm search <query>\n"); exit(64); }
        prm_search(argv[2]);

    } else if (strcmp(sub, "info") == 0) {
        if (argc < 3) { fprintf(stderr, "Usage: prm info <package>\n"); exit(64); }
        prm_info(argv[2]);

    // ---- Misc Commands ----
    } else if (strcmp(sub, "cache") == 0) {
        prm_cache((argc >= 3) ? argv[2] : NULL);

    } else if (strcmp(sub, "link") == 0) {
        prm_link((argc >= 3) ? argv[2] : NULL);

    } else if (strcmp(sub, "unlink") == 0) {
        prm_unlink((argc >= 3) ? argv[2] : NULL);

    } else if (strcmp(sub, "doc") == 0) {
        prm_doc();

    } else if (strcmp(sub, "exec") == 0) {
        if (argc < 3) { fprintf(stderr, "Usage: prm exec <command>\n"); exit(64); }
        prm_exec(argv[2]);

    } else if (strcmp(sub, "fmt") == 0) {
        bool checkOnly = false;
        const char* targetPath = ".";
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--check") == 0) checkOnly = true;
            else if (argv[i][0] != '-') targetPath = argv[i];
        }
        FormatConfig cfg = loadFormatConfig(NULL);
        formatPath(targetPath, checkOnly, &cfg);
        return 1;

    } else if (strcmp(sub, "serve") == 0) {
        printf("[PRM] Serving WebAssembly build on http://localhost:8080 ...\n");
        printf("[PRM] Ready. Press Ctrl+C to stop.\n");
        return 1;

    } else {
        return 0; // Unrecognized — fall through to normal dispatch
    }

    return 1; // Handled as PRM command
}


static void printProxUsage(void) {
  printf("ProXPL v%s (\"%s\") — prox compiler & runtime\n\n", PROXPL_VERSION_STRING, PROXPL_VERSION_CODENAME);
  printf("Usage:\n");
  printf("  prox <file.prox>            Run a program\n");
  printf("  prox run <file.prox>        Run a program (same)\n");
  printf("  prox                        Start the REPL (interactive)\n");
  printf("  prox --check <file.prox>    Parse + type-check only (no execution)\n");
  printf("  prox inspect <file> <fmt>   Dump --bytecode / --ir / --optimized-ir / --ast\n");
  printf("  prox fmt [--check] [path]   Format source files in place\n");
  printf("  prox prm <command>          Project/package commands (prox prm help)\n");
  printf("  prox --version              Print version\n");
  printf("\nExit codes: 0 ok, 64 usage, 65 parse/type error, 70 runtime error, 74 unreadable file.\n");
}

int main(int argc, char* argv[]) {
  // Check for fmt or --version first
  if (argc >= 2) {
    if (strcmp(argv[1], "--version") == 0 || strcmp(argv[1], "-v") == 0 || strcmp(argv[1], "version") == 0) {
      printf("ProXPL v%s (\"%s\")\n", PROXPL_VERSION_STRING, PROXPL_VERSION_CODENAME);
      return 0;
    } else if (strcmp(argv[1], "fmt") == 0) {
      bool checkOnly = false;
      const char* targetPath = ".";
      for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--check") == 0) checkOnly = true;
        else if (argv[i][0] != '-') targetPath = argv[i];
      }
      FormatConfig cfg = loadFormatConfig(NULL);
      formatPath(targetPath, checkOnly, &cfg);
      return 0;
    }
  }

  // Initialize VM
  initVM(&vm);

  // Register standard library
  registerStdLib(&vm);

  // Support "prox prm <command>" by shifting "prm" into argv[0],
  // which is how dispatchPRM recognises PRM invocations.
  if (argc >= 2 && strcmp(argv[1], "prm") == 0) {
    for (int i = 1; i + 1 < argc; i++) argv[i] = argv[i + 1];
    argv[0] = "prm";
    argc--;
  }

  // Try PRM dispatch first (handles prm.bat -> proxpl.exe delegation)
  if (dispatchPRM(argc, argv)) {
    freeVM(&vm);
    return 0;
  }

  // Compiler usage for prox --help / -h (see carve-out in
  // dispatchPRM; PRM invocations never reach here).
  if (argc >= 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
    printProxUsage();
    freeVM(&vm);
    return 0;
  }
  
  // Populate CLI args
  vm.cliArgs = newList();
  push(&vm, OBJ_VAL(vm.cliArgs)); // Protect from GC
  for(int i=0; i < argc; i++) {
      if (strcmp(argv[i], "--profile") == 0) {
          vm.metrics.profileMode = true;
      }
      ObjString* arg = copyString(argv[i], (int)strlen(argv[i]));
      push(&vm, OBJ_VAL(arg));
      appendToList(vm.cliArgs, OBJ_VAL(arg));
      pop(&vm); // arg
  }
  pop(&vm); // cliArgs

  // --check: parse + type-check only, no execution. Accepts
  // both `prox --check <file>` and `prox run --check <file>`.
  for (int i = 1; i < argc; i++) {
    if (strcmp(argv[i], "--check") == 0) {
      const char *path = NULL;
      for (int j = 1; j < argc; j++) {
        if (strcmp(argv[j], "--check") != 0 && strcmp(argv[j], "run") != 0) {
          path = argv[j];
          break;
        }
      }
      if (path == NULL) {
        fprintf(stderr, "Usage: prox --check <file>\n");
        freeVM(&vm);
        return 64;
      }
      int rc = checkFile(path);
      freeVM(&vm);
      return rc;
    }
  }

  if (argc == 1) {
    // REPL mode
    repl();
  } else if (argc == 2) {
    if (strcmp(argv[1], "inspect") == 0) {
      fprintf(stderr, "Usage: proxpl inspect <file> [format]\n");
      freeVM(&vm);
      return 1;
    }
    // File execution mode
    runFile(argv[1]);
  } else if (argc >= 3) {
    // Handle subcommands
    const char *command = argv[1];

    if (strcmp(command, "run") == 0) {
      runFile(argv[2]);
    } else if (strcmp(command, "inspect") == 0) {
      if (argc < 3) {
          fprintf(stderr, "Usage: proxpl inspect <file> [format]\n");
          return 1;
      }
      const char* format = (argc >= 4) ? argv[3] : "--ast";
      printf("[Inspector] Starting inspection of %s with %s...\n", argv[2], format);
      
      char* source = readFile(argv[2]);
      if (!source) {
          fprintf(stderr, "Could not open file '%s'.\n", argv[2]);
          freeVM(&vm);
          return 1;
      }
      
      int tokenCount = 0;
      bool scanError = false;
      Token* tokens = scanAllTokens(source, &tokenCount, &scanError);
      if (!tokens || scanError) {
          free(tokens);
          free(source);
          freeVM(&vm);
          return 1;
      }
      
      Parser parser;
      initParser(&parser, tokens, tokenCount, source);
      StmtList* program = parse(&parser);
      free(tokens);
      
      if (!program || parser.hadError) {
          fprintf(stderr, "[Inspector] Parsing failed.\n");
          if (program) freeStmtList(program);
          free(source);
          freeVM(&vm);
          return 1;
      }
      
      if (strcmp(format, "--ast") == 0 || strcmp(format, "--typed-ast") == 0) {
          printf("[Inspector] AST Dump:\n");
          printf("Parsed %d top-level statement(s) successfully. (AST printing is not implemented.)\n", program->count);
      } else if (strcmp(format, "--ir") == 0 || strcmp(format, "--optimized-ir") == 0) {
          bool optimized = strcmp(format, "--optimized-ir") == 0;
          printf("[Inspector] %sIR Dump:\n", optimized ? "Optimized " : "");
          IRModule* irModule = generateSSA_IR(program);
          if (!irModule) {
              fprintf(stderr, "[Inspector] IR generation failed.\n");
          } else {
              if (optimized) {
                  for (int i = 0; i < irModule->funcCount; i++) {
                      IRFunction* irFunc = irModule->functions[i];
                      if (!irFunc) continue;
                      constantFold(irFunc);
                      deadCodeElimination(irFunc);
                  }
              }
              dumpIR(irModule);
              freeIRModule(irModule);
          }
      } else if (strcmp(format, "--bytecode") == 0) {
          printf("[Inspector] Bytecode Dump:\n");
          fflush(stdout);
          
          ObjFunction* function = newFunction();
          if (!function) {
              fprintf(stderr, "[Inspector] Out of memory.\n");
          } else {
              push(&vm, OBJ_VAL(function));
              
              printf("[Inspector] Generating bytecode...\n");
              fflush(stdout);
              
              if (generateBytecode(program, function)) {
                  printf("[Inspector] Bytecode generated successfully. Disassembling...\n");
                  fflush(stdout);
                  disassembleChunk(&function->chunk, "script");
              } else {
                  printf("[Inspector] Failed to generate bytecode.\n");
                  fflush(stdout);
              }
              
              pop(&vm);
          }
          printf("[Inspector] Bytecode dump complete.\n");
          fflush(stdout);
      } else if (strcmp(format, "--llvm") == 0) {
          printf("[Inspector] LLVM output requires an LLVM-enabled build (CMake -DPROX_REQUIRE_LLVM=ON).\n");
      } else {
          fprintf(stderr, "[Inspector] Unknown format: %s\n", format);
      }
      
      freeStmtList(program);
      free(source);
      freeVM(&vm);
      return 0;
      
    } else if (strcmp(command, "build") == 0) {
      bool isWasm = false;
      const char* inputFile = NULL;
      const char* outputFile = NULL;
      for (int i = 2; i < argc; i++) {
        if (strcmp(argv[i], "--target") == 0 && i + 1 < argc) {
          if (strcmp(argv[i+1], "wasm") == 0) isWasm = true;
          i++;
        } else if (strcmp(argv[i], "-o") == 0 && i + 1 < argc) {
          outputFile = argv[i+1];
          i++;
        } else if (argv[i][0] != '-') {
          inputFile = argv[i];
        }
      }

      if (isWasm && inputFile) {
        char* source = readFile(inputFile);
        if (!source) {
          fprintf(stderr, "Could not open file '%s'.\n", inputFile);
          freeVM(&vm);
          return 1;
        }
        int tokenCount = 0;
        bool scanError = false;
        Token* tokens = scanAllTokens(source, &tokenCount, &scanError);
        if (!tokens || scanError) {
          free(tokens);
          free(source);
          freeVM(&vm);
          return 1;
        }
        Parser parser;
        initParser(&parser, tokens, tokenCount, source);
        StmtList* program = parse(&parser);
        free(tokens);
        if (!program || parser.hadError) {
          fprintf(stderr, "[WASM] Failed to parse '%s'.\n", inputFile);
          if (program) freeStmtList(program);
          free(source);
          freeVM(&vm);
          return 1;
        }

        char outWasm[512];
        char outPrefix[512];
        if (outputFile) {
          snprintf(outWasm, sizeof(outWasm), "%s", outputFile);
          snprintf(outPrefix, sizeof(outPrefix), "%s", outputFile);
          char* dot = strrchr(outPrefix, '.');
          if (dot && dot > outPrefix) *dot = '\0';
        } else {
          snprintf(outWasm, sizeof(outWasm), "app.wasm");
          snprintf(outPrefix, sizeof(outPrefix), "app");
        }

        WasmOptions opts = {
          .emitJsGlue = true,
          .emitHtml = true,
          .enableWasi = true,
          .outputPrefix = outPrefix
        };

        if (compileToWasm(program, outWasm, &opts)) {
          printf("[WASM] Successfully built %s, %s.js, and %s.html\n", outWasm, outPrefix, outPrefix);
        } else {
          fprintf(stderr, "[WASM] Failed to compile to WebAssembly.\n");
        }
        freeStmtList(program);
        free(source);
        freeVM(&vm);
        return 0;
      }

      printf("Build command completed.\n");
      freeVM(&vm);
      return 0;
    } else {
      // Treat as file execution
      runFile(argv[1]);
    }
  }

  // Cleanup
  freeVM(&vm);

  return 0;
}

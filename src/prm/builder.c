#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "prm.h"
#include "transpiler_ui.h"
#include "scanner.h"
#include "parser.h"

#ifdef _WIN32
#include <process.h>
#include <direct.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#endif
#include <sys/stat.h>

#include "compiler.h"
#include "optimizer.h"
#include "bytecode.h"
#include "vm.h"
#include "object.h"

extern VM vm;

// Helper to read file content for parsing
static char* read_file_prm(const char* path) {
    if (!path) return NULL;
    FILE* file = fopen(path, "rb");
    if (!file) return NULL;
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    long rawSize = ftell(file);
    if (rawSize < 0) {
        fclose(file);
        return NULL;
    }
    size_t size = (size_t)rawSize;
    rewind(file);
    char* buffer = malloc(size + 1);
    if (!buffer) { fclose(file); return NULL; }
    size_t read = fread(buffer, 1, size, file);
    buffer[read] = '\0';
    fclose(file);
    return buffer;
}

static Token* scan_all_tokens(const char* source, int* outCount) {
    Scanner scanner;
    initScanner(&scanner, source);
    int cap = 256;
    int count = 0;
    Token* tokens = (Token*)malloc(sizeof(Token) * (size_t)cap);
    if (!tokens) return NULL;

    for (;;) {
        if (count >= cap) {
            if (cap > 1048576) {
                free(tokens);
                return NULL;
            }
            int newCap = cap * 2;
            Token* grown = (Token*)realloc(tokens, sizeof(Token) * (size_t)newCap);
            if (!grown) {
                free(tokens);
                return NULL;
            }
            tokens = grown;
            cap = newCap;
        }
        Token t = scanToken(&scanner);
        tokens[count++] = t;
        if (t.type == TOKEN_EOF) break;
    }
    *outCount = count;
    return tokens;
}

static long get_mtime(const char* path) {
    struct stat st;
    if (stat(path, &st) == 0) return st.st_mtime;
    return 0;
}

// Invoke the ProXPL interpreter/compiler
static void invoke_compiler(const char* file, bool run) {
    if (!file || file[0] == '\0' || file[0] == '-') {
        fprintf(stderr, "[PRM] Error: Invalid file path.\n");
        return;
    }
    (void)run;
    const char* exe = "proxpl";

    // Simple validation (allow backslash paths on Windows)
    const char* p = file;
    bool safe = true;
    while (*p) {
#ifdef _WIN32
        if (strchr("&|;><`$\r\n", *p)) { safe = false; break; }
#else
        if (strchr("&|;><`$\\\r\n", *p)) { safe = false; break; }
#endif
        p++;
    }
    if (!safe) {
        fprintf(stderr, "[PRM] Error: Invalid characters in file path.\n");
        return;
    }

    if (!run) {
        printf("Compile-only mode not fully supported yet, running instead...\n");
    }
    printf("[PRM] Executing: %s \"%s\"\n", exe, file);
    
    int code = -1;
    #ifdef _WIN32
    code = _spawnlp(_P_WAIT, exe, exe, file, NULL);
    #else
    pid_t pid = fork();
    if (pid == 0) {
        execlp(exe, exe, file, (char*)NULL);
        exit(1);
    } else if (pid > 0) {
        int status;
        waitpid(pid, &status, 0);
        if (WIFEXITED(status)) code = WEXITSTATUS(status);
    }
    #endif
    
    if (code != 0) {
        printf("[PRM] Process exited with code %d\n", code);
    }
}

void prm_build(const Manifest* manifest, BuildOptions options) {
    printf("[PRM] Building project: %s v%s\n", manifest->name, manifest->version);
    
    if (options.releaseMode) printf("[PRM] Mode: Release\n");
    if (options.debugMode) printf("[PRM] Mode: Debug\n");
    if (options.profileMode) printf("[PRM] Mode: Profile\n");
    if (options.traceMode) printf("[PRM] Mode: Trace\n");
    if (options.sanitizeMode) printf("[PRM] Mode: Sanitize\n");
    
    prm_init_cache();
    prm_save_lockfile(manifest);
    
    const char* targetDir = ".proxpl/cache";
#ifdef _WIN32
    _mkdir(".proxpl");
    _mkdir(targetDir);
#else
    mkdir(".proxpl", 0777);
    mkdir(targetDir, 0777);
#endif
    
    char cacheFile[512];
    const char* ep = manifest->entryPoint;
    const char* lastSlash = strrchr(ep, '/');
    if (!lastSlash) lastSlash = strrchr(ep, '\\');
    const char* basename = lastSlash ? lastSlash + 1 : ep;
    snprintf(cacheFile, sizeof(cacheFile), "%s/%s.pxbc", targetDir, basename);

    long src_mtime = get_mtime(manifest->entryPoint);
    long cache_mtime = get_mtime(cacheFile);

    if (cache_mtime > 0 && cache_mtime >= src_mtime) {
        printf("[PRM] [Cache Hit] Loading compiled bytecode from %s\n", cacheFile);
        Chunk chunk;
        if (loadPXBC(cacheFile, &chunk) == 0) {
            ObjFunction* function = newFunction();
            function->chunk = chunk;
            push(&vm, OBJ_VAL(function));
            interpretChunk(&vm, &function->chunk);
            pop(&vm);
            return;
        } else {
            printf("[PRM] [Cache Miss] Failed to load cache, recompiling...\n");
        }
    } else {
        printf("[PRM] [Cache Miss] Source modified or unbuilt, recompiling %s...\n", manifest->entryPoint);
    }
    
    char* source = read_file_prm(manifest->entryPoint);
    if (!source) {
        fprintf(stderr, "[PRM] Error: Could not read entry point '%s'\n", manifest->entryPoint);
        return;
    }

    int tokenCount = 0;
    Token* tokens = scan_all_tokens(source, &tokenCount);
    if (!tokens) {
        fprintf(stderr, "[PRM] Error: Out of memory tokenizing '%s'.\n", manifest->entryPoint);
        free(source);
        return;
    }

    Parser parser;
    initParser(&parser, tokens, tokenCount, source);
    StmtList* statements = parse(&parser);
    free(tokens);
    if (!statements) { free(source); return; }

    optimizeAST(statements);

    ObjFunction* function = newFunction();
    push(&vm, OBJ_VAL(function));
    if (!generateBytecode(statements, function)) {
        pop(&vm); freeStmtList(statements); free(source); return;
    }

    printf("[PRM] Caching compiled artifact to %s\n", cacheFile);
    dumpPXBC(cacheFile, &function->chunk);

    interpretChunk(&vm, &function->chunk);
    pop(&vm);

    freeStmtList(statements);
    free(source);
}

void prm_inspect(const Manifest* manifest, const char* file, const char* format) {
    const char* target = file ? file : manifest->entryPoint;
    printf("[PRM] Inspecting %s (Format: %s)\n", target, format ? format : "default");
    
    char command[MAX_PATH_LEN + 64];
    const char* exe = "proxpl";
    snprintf(command, sizeof(command), "%s inspect \"%s\" %s", exe, target, format ? format : "");
    
    printf("[PRM] Executing: %s\n", command);
    int code = -1;
    #ifdef _WIN32
    code = _spawnlp(_P_WAIT, exe, exe, "inspect", target, format, NULL);
    #else
    pid_t pid = fork();
    if (pid == 0) {
        execlp(exe, exe, "inspect", target, format, (char*)NULL);
        exit(1);
    } else if (pid > 0) {
        int status;
        waitpid(pid, &status, 0);
        if (WIFEXITED(status)) code = WEXITSTATUS(status);
    }
    #endif
    
    if (code != 0) {
        printf("[PRM] Inspect process exited with code %d\n", code);
    }
}

void prm_build_web(const Manifest* manifest, const char* outputDir) {
    printf("[PRM] Building Web App: %s v%s\n", manifest->name, manifest->version);
    prm_init_cache();
    char* source = read_file_prm(manifest->entryPoint);
    if (!source) {
        fprintf(stderr, "[PRM] Error: Could not read entry point '%s'\n", manifest->entryPoint);
        return;
    }

    int tokenCount = 0;
    Token* tokens = scan_all_tokens(source, &tokenCount);
    if (!tokens) {
        fprintf(stderr, "[PRM] Error: Out of memory tokenizing '%s'.\n", manifest->entryPoint);
        free(source);
        return;
    }

    Parser parser;
    initParser(&parser, tokens, tokenCount, source);
    StmtList* statements = parse(&parser);
    free(tokens);

    if (!statements) {
        fprintf(stderr, "[PRM] Error: Parse failed for '%s'\n", manifest->entryPoint);
        free(source);
        return;
    }

    // Target directory
    char finalDir[512];
    if (outputDir) {
        snprintf(finalDir, sizeof(finalDir), "%s", outputDir);
    } else {
        snprintf(finalDir, sizeof(finalDir), "dist_%s", manifest->name);
    }

    bool foundApp = false;
    for (int i = 0; i < statements->count; i++) {
        if (statements->items[i]->type == STMT_UI_APP) {
            printf("[PRM] Found App '%s', transpiling to web...\n", statements->items[i]->as.ui_app.name);
            transpileUIAppWeb(statements->items[i], finalDir);
            foundApp = true;
            break; 
        }
    }

    if (!foundApp) {
        printf("[PRM] Error: No 'App' definition found in '%s'. 'prm build web' requires a UI App.\n", manifest->entryPoint);
    }

    freeStmtList(statements);
    free(source);
}

void prm_run(const Manifest* manifest) {
    printf("[PRM] Running project: %s v%s\n", manifest->name, manifest->version);
    prm_save_lockfile(manifest);
    invoke_compiler(manifest->entryPoint, true);
}

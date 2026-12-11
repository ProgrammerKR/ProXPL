// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

/* proxpl_api.c - public API wrappers for stable ABI
 * Exposes a minimal C-style API that callers can use to embed runtime.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../include/proxpl_api.h"
#include "../include/vm.h"
#include "../include/bytecode.h"
#include "../include/common.h"
#include "../include/file_utils.h"
#include "../include/scanner.h"
#include "../include/parser.h"
#include "../include/optimizer.h"

void proxpl_vm_init(VM *pvm) {
    if (pvm == NULL) return;
    if (pvm != &vm && vm.stackTop == NULL) {
        initVM(&vm);
    }
    initVM(pvm); 
}

void proxpl_vm_free(VM *pvm) {
    if (pvm == NULL) return;
    freeVM(pvm);
}

InterpretResult proxpl_interpret_chunk(VM *pvm, const Chunk *chunk) {
    if (pvm == NULL || chunk == NULL) return INTERPRET_RUNTIME_ERROR;
    Chunk copy = *chunk;
    return interpretChunk(pvm, &copy);
}

InterpretResult proxpl_interpret_file(VM *pvm, const char *path) {
    if (pvm == NULL || path == NULL) return INTERPRET_RUNTIME_ERROR;
    char* source = readFile(path);
    if (source == NULL) return INTERPRET_COMPILE_ERROR;

    trackSource(pvm, source);
    pvm->source = source;

    Scanner scanner;
    initScanner(&scanner, source);
    int cap = 1024;
    Token* tokens = (Token*)malloc(sizeof(Token) * (size_t)cap);
    if (!tokens) return INTERPRET_COMPILE_ERROR;

    int count = 0;
    bool scanError = false;
    for (;;) {
        Token t = scanToken(&scanner);
        if (count >= cap) {
            cap *= 2;
            Token* nb = (Token*)realloc(tokens, sizeof(Token) * (size_t)cap);
            if (!nb) { free(tokens); return INTERPRET_COMPILE_ERROR; }
            tokens = nb;
        }
        tokens[count++] = t;
        if (t.type == TOKEN_ERROR) { scanError = true; break; }
        if (t.type == TOKEN_EOF) break;
    }
    if (scanError) {
        free(tokens);
        return INTERPRET_COMPILE_ERROR;
    }

    Parser parser;
    initParser(&parser, tokens, count, source);
    StmtList* statements = parse(&parser);
    if (parser.hadError || statements == NULL) {
        if (statements) freeStmtList(statements);
        free(tokens);
        return INTERPRET_COMPILE_ERROR;
    }

    optimizeAST(statements);
    InterpretResult result = interpretAST(pvm, statements);
    freeStmtList(statements);
    free(tokens);
    return result;
}

int proxpl_write_chunk_to_file(const char *path, const Chunk *chunk) {
    return dumpPXBC(path, chunk);
}

int proxpl_read_chunk_from_file(const char *path, Chunk *out) {
    return loadPXBC(path, out);
}


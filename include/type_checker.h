// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

/*
 * Type Checker Header
 * -------------------
 * Responsible for static analysis, type inference, and validation.
 */

#ifndef PROX_TYPE_CHECKER_H
#define PROX_TYPE_CHECKER_H

#include "ast.h"
#include "common.h"

// --- Symbol Table for Scoping ---
typedef struct Symbol {
    char* name;
    TypeInfo type;
    struct Symbol* next; // Hash collision chain
} Symbol;

#define TABLE_SIZE 256

typedef struct Scope {
    Symbol* table[TABLE_SIZE];
    struct Scope* parent;
} Scope;

typedef struct {
    int errorCount;
    Scope* currentScope;
    // One-shot flag: when set, the next STMT_FUNC_DECL checked does
    // NOT register its name as a bare symbol (and the flag clears).
    // Used for class/trait/layer methods: at runtime a bare name
    // inside a method resolves to a local or global, never to a
    // method (methods are reached via this./obj./Class.), so
    // registering method names as bare symbols made the checker
    // resolve e.g. split(s, ",") inside split(s) to the method
    // itself and report false arity errors (std/lib/regex.prox).
    // It also leaked method names into the enclosing scope.
    bool suppressNextFuncDefine;
    // Declared return type of the innermost function whose body is
    // being checked, or NULL when there is none / the function has
    // no return annotation (permissive). STMT_RETURN matches its
    // value against this (the old TODO in the RETURN case). Lambdas
    // are not body-checked by this checker, so returns inside them
    // never consult it.
    TypeInfo* currentReturnType;
    // Name of the class whose methods are currently being
    // checked (NULL outside class bodies). Names `this`
    // expressions for nominal class checking; restored after
    // the class body.
    char* currentClassName;
    // Superclass registry for nominal compatibility: parallel
    // arrays (classSupers[i] is the superclass of classNames[i],
    // NULL when none). Checker-owned copies, freed by
    // freeTypeChecker.
    char** classNames;
    char** classSupers;
    int classCount;
    int classCapacity;
} TypeChecker;

// --- API ---
void initTypeChecker(TypeChecker *checker);
bool checkTypes(TypeChecker *checker, StmtList *statements);
void freeTypeChecker(TypeChecker *checker);

// --- Helpers exposed for other compiler types ---
TypeInfo resolveVariableType(TypeChecker* checker, const char* name);

#endif

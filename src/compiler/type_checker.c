// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include "type_checker.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// --- Memory & Helper Functions ---

// Stack of enclosing class names, set while checking method
// bodies so `this` expressions carry the class name (nominal
// enforcement). Set/reset in STMT_CLASS_DECL; single-threaded
// checker, restore-on-exit semantics.
static TypeInfo createType(TypeKind kind) {
    TypeInfo t;
    memset(&t, 0, sizeof(TypeInfo));
    t.kind = kind;
    return t;
}

// Map a parameter annotation name to a TypeInfo, mirroring the
// parser's annotationTypeKind set for returns. `any` becomes
// nameless UNKNOWN (fully permissive). Any other name is a
// nominal type: TYPE_CLASS with the name attached, so call-site
// checking can reject values that are not instances of (or
// subclasses of) that class. UNKNOWN-actual arguments stay
// permissive — unannotated/dynamic values are not rejected.
static TypeInfo paramAnnotationType(const char* name) {
    if (strcmp(name, "int") == 0) return createType(TYPE_INT);
    if (strcmp(name, "float") == 0) return createType(TYPE_FLOAT);
    if (strcmp(name, "string") == 0) return createType(TYPE_STRING);
    if (strcmp(name, "bool") == 0) return createType(TYPE_BOOL);
    if (strcmp(name, "void") == 0) return createType(TYPE_VOID);
    if (strcmp(name, "func") == 0 || strcmp(name, "function") == 0) {
        return createType(TYPE_FUNCTION);
    }
    if (strcmp(name, "any") == 0) return createType(TYPE_UNKNOWN);
    TypeInfo t = createType(TYPE_CLASS);
    t.name = strdup(name);
    return t;
}

// Structural type equality (upstream issue #40).
//
// Rules:
//  - TYPE_UNKNOWN is the dynamic/any type. It is compatible with every
//    type, so unresolved or inferred-unknown types never poison an
//    otherwise valid program. Exception: when BOTH unknowns carry a
//    name (annotation-only types produced by the parser for intents
//    and annotated returns), the name is the type identity and the
//    names must match.
//  - Named nominal types (class/interface/context/layer) compare by
//    name, as before.
//  - Function types compare structurally: return types recursively,
//    and parameter lists when both signatures are known (same arity
//    and recursively equal parameter types). A missing return type or
//    missing parameter list means "signature not recorded" (e.g.
//    lambdas) and is permissive rather than a mismatch -- this keeps
//    dynamic ProXPL code (higher-order functions, native callbacks)
//    checking cleanly while catching genuinely incompatible declared
//    signatures, e.g. assigning a `func() : string` where a
//    `func() : int` is held.
//  - Recursion depth is capped; beyond the cap types are treated as
//    equal (permissive) so pathological annotation nesting in a
//    hostile AST cannot overflow the C stack here.
#define TYPE_EQUALITY_MAX_DEPTH 64

static bool isTypesEqualDepth(TypeInfo t1, TypeInfo t2, int depth) {
    if (depth > TYPE_EQUALITY_MAX_DEPTH) return true;

    if (t1.kind == TYPE_UNKNOWN || t2.kind == TYPE_UNKNOWN) {
        if (t1.kind == TYPE_UNKNOWN && t2.kind == TYPE_UNKNOWN &&
            t1.name && t2.name) {
            return strcmp(t1.name, t2.name) == 0;
        }
        return true;
    }
    if (t1.kind != t2.kind) return false;

    // For named nominal types, compare names safely
    if (t1.kind == TYPE_CLASS || t1.kind == TYPE_INTERFACE ||
        t1.kind == TYPE_CONTEXT || t1.kind == TYPE_LAYER) {
        if (t1.name && t2.name) return strcmp(t1.name, t2.name) == 0;
        return t1.name == t2.name;
    }

    if (t1.kind == TYPE_FUNCTION) {
        if (t1.returnType && t2.returnType &&
            !isTypesEqualDepth(*t1.returnType, *t2.returnType, depth + 1)) {
            return false;
        }
        if (t1.paramTypes && t2.paramTypes) {
            if (t1.paramCount != t2.paramCount) return false;
            for (int i = 0; i < t1.paramCount; i++) {
                if (!isTypesEqualDepth(t1.paramTypes[i], t2.paramTypes[i],
                                       depth + 1)) {
                    return false;
                }
            }
        }
    }
    return true;
}

static bool isTypesEqual(TypeInfo t1, TypeInfo t2) {
    return isTypesEqualDepth(t1, t2, 0);
}

// --- Superclass registry (nominal compatibility) ---
// Kept out of TypeInfo on purpose: symbol types duplicate some
// strings and borrow others (AST-owned), while this registry is
// fully owned by the checker and freed in freeTypeChecker.

static const char* classSuperOf(TypeChecker* checker, const char* className) {
    if (!className) return NULL;
    for (int i = 0; i < checker->classCount; i++) {
        if (strcmp(checker->classNames[i], className) == 0) {
            return checker->classSupers[i];
        }
    }
    return NULL;
}

static void registerClassSuper(TypeChecker* checker, const char* className, const char* superclassName) {
    if (!className) return;
    for (int i = 0; i < checker->classCount; i++) {
        if (strcmp(checker->classNames[i], className) == 0) {
            free(checker->classSupers[i]);
            checker->classSupers[i] = superclassName ? strdup(superclassName) : NULL;
            return;
        }
    }
    if (checker->classCount >= checker->classCapacity) {
        int newCap = checker->classCapacity ? checker->classCapacity * 2 : 16;
        checker->classNames = (char**)realloc(checker->classNames, sizeof(char*) * (size_t)newCap);
        checker->classSupers = (char**)realloc(checker->classSupers, sizeof(char*) * (size_t)newCap);
        checker->classCapacity = newCap;
    }
    checker->classNames[checker->classCount] = strdup(className);
    checker->classSupers[checker->classCount] = superclassName ? strdup(superclassName) : NULL;
    checker->classCount++;
}

// True when `sub` is `super` or (transitively) extends it.
// Depth-capped so cyclic hierarchies terminate (as incompatible).
static bool isNominalSubclass(TypeChecker* checker, const char* sub, const char* super) {
    if (!sub || !super) return false;
    const char* cur = sub;
    for (int depth = 0; depth < 64 && cur != NULL; depth++) {
        if (strcmp(cur, super) == 0) return true;
        cur = classSuperOf(checker, cur);
    }
    return false;
}

// isTypesEqual plus nominal subclass compatibility for named
// class types (a Sub value satisfies a Base-typed slot).
static bool typesCompatible(TypeChecker* checker, TypeInfo expected, TypeInfo actual) {
    if (expected.kind == TYPE_CLASS && expected.name != NULL &&
        actual.kind == TYPE_CLASS && actual.name != NULL) {
        return isNominalSubclass(checker, actual.name, expected.name);
    }
    // Parser-produced nominal annotations (return/var annotations go
    // through annotationTypeKind) are named TYPE_UNKNOWN, which
    // isTypesEqual treats as permissive against everything. A
    // named-unknown expected type matched against a named class
    // actual is still a nominal comparison and must be checked.
    if (expected.kind == TYPE_UNKNOWN && expected.name != NULL &&
        actual.kind == TYPE_CLASS && actual.name != NULL) {
        return isNominalSubclass(checker, actual.name, expected.name);
    }
    return isTypesEqual(expected, actual);
}

static TypeInfo duplicateType(TypeInfo type) {
    TypeInfo copy = type;
    if (type.name) copy.name = strdup(type.name);
    if (type.returnType) {
        copy.returnType = (TypeInfo*)malloc(sizeof(TypeInfo));
        if (copy.returnType) {
            *copy.returnType = duplicateType(*type.returnType);
        }
    }
    if (type.paramTypes) {
        // Preserve even an empty recorded signature (paramCount == 0):
        // EXPR_CALL uses paramTypes != NULL as 'arity is recorded',
        // so dropping the array would silently disable exact-arity
        // checking for zero-parameter functions and builtins.
        size_t slots = type.paramCount > 0 ? (size_t)type.paramCount : 1;
        copy.paramTypes = (TypeInfo*)calloc(slots, sizeof(TypeInfo));
        if (copy.paramTypes) {
            for (int i = 0; i < type.paramCount; i++) {
                copy.paramTypes[i] = duplicateType(type.paramTypes[i]);
            }
        }
    } else {
        copy.paramTypes = NULL;
    }
    return copy;
}


// --- Symbol Table Helpers ---

static Scope* beginScope(TypeChecker* checker) {
    Scope* scope = (Scope*)malloc(sizeof(Scope));
    if (!scope) {
        fprintf(stderr, "Fatal: Out of memory for scope.\n");
        exit(1);
    }
    memset(scope->table, 0, sizeof(scope->table));
    scope->parent = checker->currentScope;
    checker->currentScope = scope;
    return scope;
}

static void freeTypeInfoMembers(TypeInfo type) {
    if (type.name) free(type.name);
    if (type.returnType) {
        freeTypeInfoMembers(*type.returnType);
        free(type.returnType);
    }
    if (type.paramTypes) {
        for (int i = 0; i < type.paramCount; i++) {
            freeTypeInfoMembers(type.paramTypes[i]);
        }
        free(type.paramTypes);
    }
}

static void endScope(TypeChecker* checker) {
    Scope* scope = checker->currentScope;
    checker->currentScope = scope->parent;
    
    // Free symbols in this scope
    for (int i = 0; i < TABLE_SIZE; i++) {
        Symbol* sym = scope->table[i];
        while (sym) {
            Symbol* next = sym->next;
            // Free members of TypeInfo recursively
            freeTypeInfoMembers(sym->type);
            free(sym->name);
            free(sym);
            sym = next;
        }
    }
    free(scope);
}

static unsigned int hash(const char* name) {
    unsigned int h = 2166136261u;
    for (; *name; name++) {
        h ^= *name;
        h *= 16777619;
    }
    return h % TABLE_SIZE;
}

static void defineSymbol(TypeChecker* checker, const char* name, TypeInfo type) {
    Scope* scope = checker->currentScope;
    unsigned int idx = hash(name);
    
    Symbol* sym = (Symbol*)malloc(sizeof(Symbol));
    sym->name = strdup(name);
    sym->type = duplicateType(type);
    sym->next = scope->table[idx];
    scope->table[idx] = sym;
}

static void updateSymbol(TypeChecker* checker, const char* name, TypeInfo type) {
    Scope* scope = checker->currentScope;
    unsigned int idx = hash(name);
    
   // Search through all scopes to find and update the symbol
    while (scope) {
        Symbol* sym = scope->table[idx];
        while (sym) {
            if (strcmp(sym->name, name) == 0) {
                if (sym->type.name) free(sym->type.name);
                if (sym->type.paramTypes) {
                    for(int j=0; j<sym->type.paramCount; j++) {
                        freeTypeInfoMembers(sym->type.paramTypes[j]);
                    }
                    free(sym->type.paramTypes);
                }
                if (sym->type.returnType) {
                    freeTypeInfoMembers(*sym->type.returnType);
                    free(sym->type.returnType);
                }

                // Update the type (including taint status)
                sym->type = duplicateType(type);
                return;
            }
            sym = sym->next;
        }
        scope = scope->parent;
    }
}


static TypeInfo lookupSymbol(TypeChecker* checker, const char* name) {
    Scope* scope = checker->currentScope;
    unsigned int idx = hash(name);
    
    while (scope) {
        Symbol* sym = scope->table[idx];
        while (sym) {
            if (strcmp(sym->name, name) == 0) return duplicateType(sym->type);
            sym = sym->next;
        }
        scope = scope->parent;
    }
    
    return createType(TYPE_UNKNOWN);
}

// helpers exposed
TypeInfo resolveVariableType(TypeChecker* checker, const char* name) {
    return lookupSymbol(checker, name);
}

// --- Type Checking Logic ---

static void error(TypeChecker* checker, int line, const char* msg) {
    fprintf(stderr, "[Type Error] Line %d: %s\n", line, msg);
    checker->errorCount++;
}

static TypeInfo checkExpr(TypeChecker* checker, Expr* expr);
static void checkStmt(TypeChecker* checker, Stmt* stmt);

static TypeInfo checkBinary(TypeChecker* checker, Expr* expr) {
    TypeInfo l = checkExpr(checker, expr->as.binary.left);
    TypeInfo r = checkExpr(checker, expr->as.binary.right);

    const char* op = expr->as.binary.operator;
    
    // If operands are unknown, we can't strict check, so we propagate unknown or assume valid?
    // Let's be safe: if unknown, we can't guarantee safety, but usually in static analysis we warn.
    // Here we will allow it to proceed as Unknown to avoid cascading errors.
    // DEBUG:
    // printf("Binary '%s' L:%d R:%d at line %d\\n", op, l.kind, r.kind, expr->line);
    
    if (l.kind == TYPE_UNKNOWN || r.kind == TYPE_UNKNOWN) {
        TypeInfo result = createType(TYPE_UNKNOWN);
        // Propagate taint: if either operand is tainted, result is tainted
        result.isTainted = l.isTainted || r.isTainted;
        freeTypeInfoMembers(l);
        freeTypeInfoMembers(r);
        return result;
    }

    // Arithmetic: +, -, *, /, %, **
    if (strcmp(op, "+") == 0 || strcmp(op, "-") == 0 || 
        strcmp(op, "*") == 0 || strcmp(op, "/") == 0 ||
        strcmp(op, "%") == 0 || strcmp(op, "**") == 0) {
        
        TypeInfo result;
        bool movedLeft = false;
        
        if (l.kind == TYPE_INT && r.kind == TYPE_INT) {
            result = l; // Int + Int = Int
            movedLeft = true;
        } else if (l.kind == TYPE_FLOAT && r.kind == TYPE_FLOAT) {
            result = l; // Float + Float = Float
            movedLeft = true;
        } else if ((l.kind == TYPE_INT && r.kind == TYPE_FLOAT) || 
                   (l.kind == TYPE_FLOAT && r.kind == TYPE_INT)) {
            // Promotion
            result = createType(TYPE_FLOAT);
        } else if (strcmp(op, "+") == 0) {
            // String Concatenation
            if (l.kind == TYPE_STRING && r.kind == TYPE_STRING) {
                result = l;
                movedLeft = true;
            } else if (l.kind == TYPE_STRING || r.kind == TYPE_STRING) {
                // Maybe allow String + Int -> String?
                result = createType(TYPE_STRING);
            } else {
                // Allow arithmetic on unknown types (for dynamic typing)
                result = createType(TYPE_UNKNOWN);
            }
        } else {
            // Allow arithmetic on unknown/mixed types (dynamic typing)
            result = createType(TYPE_UNKNOWN);
        }
        
        // Propagate taint: if either operand is tainted, result is tainted
        result.isTainted = l.isTainted || r.isTainted;
        if (!movedLeft) freeTypeInfoMembers(l);
        freeTypeInfoMembers(r);
        return result;
    }

    // Bitwise: &, |, ^, <<, >>
    if (strcmp(op, "&") == 0 || strcmp(op, "|") == 0 ||
        strcmp(op, "^") == 0 || strcmp(op, "<<") == 0 ||
        strcmp(op, ">>") == 0) {
        TypeInfo result = (l.kind == TYPE_INT && r.kind == TYPE_INT)
                              ? createType(TYPE_INT)
                              : createType(TYPE_FLOAT);
        result.isTainted = l.isTainted || r.isTainted;
        freeTypeInfoMembers(l);
        freeTypeInfoMembers(r);
        return result;
    }
    
    // Comparisons: <, >, <=, >=
    if (strcmp(op, "<") == 0 || strcmp(op, ">") == 0 || 
        strcmp(op, "<=") == 0 || strcmp(op, ">=") == 0) {
        bool taint = l.isTainted || r.isTainted;
        bool valid = (l.kind == TYPE_INT || l.kind == TYPE_FLOAT || l.kind == TYPE_UNKNOWN || l.kind == TYPE_CLASS) &&
                     (r.kind == TYPE_INT || r.kind == TYPE_FLOAT || r.kind == TYPE_UNKNOWN || r.kind == TYPE_CLASS);
        freeTypeInfoMembers(l);
        freeTypeInfoMembers(r);
        if (!valid) {
            error(checker, expr->line, " Comparison operands must be numbers.");
        }
        TypeInfo result = createType(TYPE_BOOL);
        result.isTainted = taint;
        return result;
    }

    // Equality: ==, !=
    if (strcmp(op, "==") == 0 || strcmp(op, "!=") == 0) {
        if (!isTypesEqual(l, r)) {
            // Equality between different types evaluates dynamically
        }
        TypeInfo result = createType(TYPE_BOOL);
        // Equality checks on tainted data produce tainted bool
        result.isTainted = l.isTainted || r.isTainted;
        freeTypeInfoMembers(l);
        freeTypeInfoMembers(r);
        return result;
    }

    TypeInfo result = createType(TYPE_UNKNOWN);
    result.isTainted = l.isTainted || r.isTainted;
    freeTypeInfoMembers(l);
    freeTypeInfoMembers(r);
    return result;
}

static TypeInfo checkUnary(TypeChecker* checker, Expr* expr) {
    TypeInfo r = checkExpr(checker, expr->as.unary.right);
    const char* op = expr->as.unary.operator;

    if (strcmp(op, "!") == 0) {
        if (r.kind != TYPE_BOOL && r.kind != TYPE_UNKNOWN && r.kind != TYPE_CLASS) {
            error(checker, expr->line, "Example error: '!' requires boolean operand.");
        }
        TypeInfo res = createType(TYPE_BOOL);
        res.isTainted = r.isTainted;
        freeTypeInfoMembers(r);
        return res;
    }
    if (strcmp(op, "-") == 0 || strcmp(op, "~") == 0) {
        if (r.kind != TYPE_INT && r.kind != TYPE_FLOAT && r.kind != TYPE_UNKNOWN && r.kind != TYPE_CLASS) {
            error(checker, expr->line, "Negation requires numeric operand.");
        }
        return r; // Returns same type (Int, Float, Class or Unknown)
    }
    freeTypeInfoMembers(r);
    return createType(TYPE_UNKNOWN);
}

static TypeInfo checkExpr(TypeChecker* checker, Expr* expr) {
    if (!expr) return createType(TYPE_VOID);

    TypeInfo result = createType(TYPE_UNKNOWN);
    
    switch (expr->type) {
        case EXPR_LITERAL: {
            // Need to inspect Value type
            Value v = expr->as.literal.value;
            if (IS_BOOL(v)) result = createType(TYPE_BOOL);
            else if (IS_NUMBER(v)) {
                // The VM has a single number type (double), but the
                // checker keeps INT/FLOAT apart so annotations and
                // inferred variable types mean something: a literal
                // with a whole value (and no fraction) is INT, any
                // other numeric literal is FLOAT. Arithmetic promotion
                // (INT op INT = INT, mixed = FLOAT) lives in
                // checkBinary; INT widens to FLOAT where a FLOAT is
                // expected, never the reverse.
                double d = AS_NUMBER(v);
                bool whole = (d >= -9007199254740991.0 && d <= 9007199254740991.0 &&
                              d == (double)(long long)d &&
                              !expr->as.literal.isFloatLiteral);
                result = createType(whole ? TYPE_INT : TYPE_FLOAT);
            }
            else if (IS_NIL(v)) result = createType(TYPE_VOID);
            else if (IS_OBJ(v)) {
                // Assume string for now if ObjString
                result = createType(TYPE_STRING);
            }
            break;
        }
            
        case EXPR_BINARY:
            result = checkBinary(checker, expr);
            break;
            
        case EXPR_UNARY:
            result = checkUnary(checker, expr);
            break;

        case EXPR_GROUPING:
            result = checkExpr(checker, expr->as.grouping.expression);
            break;
            
        case EXPR_VARIABLE:
            result = lookupSymbol(checker, expr->as.variable.name);
            if (result.kind == TYPE_UNKNOWN) {
                // error(checker, expr->line, "Undefined variable."); 
                // Don't error if it's truly unknown (maybe from function param without type),
                // but usually lookup returns UNKNOWN if NOT FOUND.
                // We need to distinguish Not Found vs Unknown Type.
                // For this simple implementation, UNKNOWN means either.
            }
            break;

        case EXPR_ASSIGN: {
            TypeInfo varType = lookupSymbol(checker, expr->as.assign.name);
            TypeInfo valType = checkExpr(checker, expr->as.assign.value);
            
             if (varType.kind == TYPE_UNKNOWN) {
                 // If the variable is unknown, it might be:
                 // 1. Not declared (Error)
                 // 2. Declared but inferred as Unknown (Valid dynamic)
                 // Since we cannot distinguish easily without better symbol table API,
                 // and we want to allow dynamic types (Any), we will NOT error here.
                 // This fixes the bug where reassignment to inferred variables fails.
             } else {
                if (!typesCompatible(checker, varType, valType) && valType.kind != TYPE_UNKNOWN) {
                    if (!(varType.kind == TYPE_FLOAT && valType.kind == TYPE_INT)) {
                        error(checker, expr->line, "Type mismatch in assignment.");
                    }
                }
                // IFC Check: Flow-sensitive taint tracking
                // If assigning a tainted value to a pure variable, update the variable to become tainted
                if (valType.isTainted && !varType.isTainted) {
                    // Update the symbol table to reflect that this variable is now tainted
                    TypeInfo newType = varType;
                    newType.isTainted = true;
                    updateSymbol(checker, expr->as.assign.name, newType);
                }
            }
            freeTypeInfoMembers(varType);
            result = valType;
            break;
        }

        case EXPR_CALL: {
             TypeInfo callee = checkExpr(checker, expr->as.call.callee);
             ExprList* args = expr->as.call.arguments;
             int argCount = args ? args->count : 0;

             // Check argument expressions, retaining their types for
             // structural argument checking below.
             TypeInfo* argTypes = NULL;
             if (argCount > 0) {
                 argTypes = (TypeInfo*)malloc(sizeof(TypeInfo) * (size_t)argCount);
                 if (argTypes) {
                     for (int i = 0; i < argCount; i++) {
                         argTypes[i] = checkExpr(checker, args->items[i]);
                     }
                 }
             }

             if (callee.kind == TYPE_FUNCTION || callee.kind == TYPE_CLASS) {
                 if (callee.returnType) {
                     result = duplicateType(*callee.returnType); // Deep copy return type
                 } else if (callee.kind == TYPE_CLASS) {
                     result = duplicateType(callee); // Constructor returns class instance
                 }
                 // Structural call checking (issue #40): when the
                 // callee's signature is recorded, enforce arity
                 // exactly and parameter types structurally. Unknown
                 // expected/actual types are permissive (dynamic
                 // values), and int widens to float, matching the
                 // existing assignment rules. Classes have no recorded
                 // parameter list, so constructor calls are only
                 // arity-checked when a signature exists.
                 if (callee.paramTypes) {
                     if (argCount != callee.paramCount) {
                         error(checker, expr->line, "Wrong number of arguments in call.");
                     } else if (argTypes) {
                         for (int i = 0; i < argCount; i++) {
                             TypeInfo expected = callee.paramTypes[i];
                             TypeInfo actual = argTypes[i];
                             if (actual.kind == TYPE_UNKNOWN) {
                                 continue;
                             }
                             if (expected.kind == TYPE_UNKNOWN &&
                                 expected.name == NULL) {
                                 continue;
                             }
                             if (expected.kind == TYPE_CLASS &&
                                 actual.kind != TYPE_CLASS) {
                                 // Nominal parameter: only class
                                 // instances (or unknowns, skipped
                                 // above) satisfy it.
                                 error(checker, expr->line,
                                       "Argument type mismatch in call.");
                                 break;
                             }
                             if (!typesCompatible(checker, expected, actual) &&
                                 !(expected.kind == TYPE_FLOAT &&
                                   actual.kind == TYPE_INT)) {
                                 error(checker, expr->line,
                                       "Argument type mismatch in call.");
                                 break;
                             }
                         }
                     }
                 }
             } else if (callee.kind == TYPE_UNKNOWN) {
                 // Dynamic callee (native, higher-order unknown): assume it works
             } else {
                 error(checker, expr->line, "Attempt to call non-function.");
             }
             if (argTypes) {
                 for (int i = 0; i < argCount; i++) freeTypeInfoMembers(argTypes[i]);
                 free(argTypes);
             }
             freeTypeInfoMembers(callee);
             break;
        }

        case EXPR_GET:
            freeTypeInfoMembers(checkExpr(checker, expr->as.get.object));
            result = createType(TYPE_UNKNOWN);
            break;

        case EXPR_SET:
            freeTypeInfoMembers(checkExpr(checker, expr->as.set.object));
            result = checkExpr(checker, expr->as.set.value);
            break;

        case EXPR_THIS:
            result = createType(TYPE_CLASS);
            result.name = checker->currentClassName
                ? strdup(checker->currentClassName) : NULL;
            break;

        case EXPR_NEW: {
             Expr *clazzExpr = expr->as.new_expr.clazz;
             if (clazzExpr && clazzExpr->type == EXPR_VARIABLE) {
                 // Instance of the named class: carry the name so
                 // nominal parameter checking can compare it.
                 result = createType(TYPE_CLASS);
                 const char *cn = clazzExpr->as.variable.name;
                 result.name = cn ? strdup(cn) : NULL;
             } else {
                 freeTypeInfoMembers(checkExpr(checker, clazzExpr));
                 result = createType(TYPE_CLASS);
             }
             if (expr->as.new_expr.args) {
                 for(int i=0; i<expr->as.new_expr.args->count; i++) {
                     freeTypeInfoMembers(checkExpr(checker, expr->as.new_expr.args->items[i]));
                 }
             }
             break;
        }


        case EXPR_INDEX: {
            // Array/Matrix indexing returns tainted values (IFC)
            freeTypeInfoMembers(checkExpr(checker, expr->as.index.target));
            TypeInfo index = checkExpr(checker, expr->as.index.index);

            // Index should be numeric or string (for dictionary-like access)
            if (index.kind != TYPE_INT && index.kind != TYPE_FLOAT &&
                index.kind != TYPE_STRING && index.kind != TYPE_UNKNOWN) {
                error(checker, expr->line, "Array index must be a number or string.");
            }
            freeTypeInfoMembers(index);

            // For arrays/lists, we don't have element type info, so return UNKNOWN
            // The key point is marking it as TAINTED
            result = createType(TYPE_UNKNOWN);
            result.isTainted = true; // Array access is tainted by default (IFC)
            break;
        }

        case EXPR_SANITIZE: {
            TypeInfo val = checkExpr(checker, expr->as.sanitize.value);
            result = val;
            result.isTainted = false; // Mark as pure
            break;
        }

        case EXPR_UNWRAP: {
            TypeInfo val = checkExpr(checker, expr->as.unwrap.expression);
            // Result of unwrap is unknown (since we don't have generics in type checker)
            result = createType(TYPE_UNKNOWN);
            result.isTainted = val.isTainted;
            freeTypeInfoMembers(val);
            break;
        }

        case EXPR_LIST: {
             // Preserve existing type info if set (e.g. Tensor tag from Parser)
             if (expr->inferredType.name && strncmp(expr->inferredType.name, "__TENSOR__", 10) == 0) {
                 result.name = expr->inferredType.name;
                 expr->inferredType.name = NULL;
                 result.paramCount = expr->inferredType.paramCount;
             }
             
             // Check elements
             if (expr->as.list.elements) {
                 for(int i=0; i<expr->as.list.elements->count; i++) {
                     TypeInfo elemType = checkExpr(checker, expr->as.list.elements->items[i]);
                     result.isTainted = result.isTainted || elemType.isTainted;
                     freeTypeInfoMembers(elemType);
                 }
             }
             break;
        }

        case EXPR_LAMBDA: {
            result = createType(TYPE_FUNCTION);
            break;
        }

        case EXPR_TEMPLATE_LITERAL: {
            result = createType(TYPE_STRING);
            if (expr->as.template_literal.parts) {
                for (int i = 0; i < expr->as.template_literal.parts->count; i++) {
                    TypeInfo partType = checkExpr(checker, expr->as.template_literal.parts->items[i]);
                    result.isTainted = result.isTainted || partType.isTainted;
                    freeTypeInfoMembers(partType);
                }
            }
            break;
        }

        case EXPR_SAFE_GET: {
            TypeInfo objType = checkExpr(checker, expr->as.safe_get.object);
            result.isTainted = result.isTainted || objType.isTainted;
            freeTypeInfoMembers(objType);
            break;
        }

        case EXPR_SAFE_INDEX: {
            TypeInfo targetType = checkExpr(checker, expr->as.safe_index.target);
            result.isTainted = result.isTainted || targetType.isTainted;
            freeTypeInfoMembers(targetType);
            TypeInfo indexType = checkExpr(checker, expr->as.safe_index.index);
            result.isTainted = result.isTainted || indexType.isTainted;
            freeTypeInfoMembers(indexType);
            break;
        }

        case EXPR_SAFE_INVOKE: {
            TypeInfo objType = checkExpr(checker, expr->as.safe_invoke.object);
            result.isTainted = result.isTainted || objType.isTainted;
            freeTypeInfoMembers(objType);
            if (expr->as.safe_invoke.arguments) {
                for (int i = 0; i < expr->as.safe_invoke.arguments->count; i++) {
                    TypeInfo argType = checkExpr(checker, expr->as.safe_invoke.arguments->items[i]);
                    result.isTainted = result.isTainted || argType.isTainted;
                    freeTypeInfoMembers(argType);
                }
            }
            break;
        }

        case EXPR_COALESCE: {
            TypeInfo leftType = checkExpr(checker, expr->as.coalesce.left);
            result.isTainted = result.isTainted || leftType.isTainted;
            freeTypeInfoMembers(leftType);
            TypeInfo rightType = checkExpr(checker, expr->as.coalesce.right);
            result.isTainted = result.isTainted || rightType.isTainted;
            freeTypeInfoMembers(rightType);
            break;
        }

        default:
            // Relaxed for others
            break;
    }
    
    // Stash result for later readers (bytecode_gen inspects
    // inferredType), freeing any previous stash first: the same AST
    // is checked twice (runFile gates, then interpretAST gates
    // again), and overwriting without freeing leaked the previous
    // stash on every node whose type owned allocations (calling
    // clock()/len() or any annotated function cost one 48-byte
    // TypeInfo node per pass). AST teardown frees the final stash
    // (ast.c freeExpr -> freeTypeInfoFields); callers free the
    // returned duplicate as before.
    freeTypeInfoMembers(expr->inferredType);
    expr->inferredType = result;
    return duplicateType(expr->inferredType);
}

static void checkStmt(TypeChecker* checker, Stmt* stmt) {
    if (!stmt) return;

    switch (stmt->type) {
        case STMT_VAR_DECL: {
            TypeInfo declaredType = stmt->as.var_decl.type;
            
            // If initialized, check compatibility
            if (stmt->as.var_decl.initializer) {
                TypeInfo initType = checkExpr(checker, stmt->as.var_decl.initializer);
                
                if (declaredType.kind == TYPE_UNKNOWN) {
                    // Inference
                    freeTypeInfoMembers(stmt->as.var_decl.type);
                    stmt->as.var_decl.type = initType;
                    declaredType = stmt->as.var_decl.type;
                } else {
                    if (!typesCompatible(checker, declaredType, initType) && initType.kind != TYPE_UNKNOWN) {
                        // Allow Int -> Float
                        if (!(declaredType.kind == TYPE_FLOAT && initType.kind == TYPE_INT)) {
                             error(checker, stmt->line, "Variable initializer type mismatch.");
                        }
                    }
                    freeTypeInfoMembers(initType);
                }
            } else {
                // No initializer. If type is unknown, that's an issue for static typing.
                if (declaredType.kind == TYPE_UNKNOWN) {
                     // error(checker, stmt->line, "Variable requires type or initializer.");
                     // Allow for now, will be TYPE_UNKNOWN (dynamic)
                }
            }
            
            
            // Temporal Check
            if (stmt->as.var_decl.isTemporal) {
                if (stmt->as.var_decl.ttl <= 0) {
                     error(checker, stmt->line, "Temporal variables must have a positive decay duration (TTL > 0).");
                }
            }

            defineSymbol(checker, stmt->as.var_decl.name, declaredType);
            break;
        }
        
        case STMT_FUNC_DECL: {
            // Consume a pending method-suppression request (see
            // TypeChecker.suppressNextFuncDefine). Only the decl the
            // flag was set for (a class/trait/layer method) is
            // affected; nested func decls in the body register
            // normally because the flag clears here.
             bool suppressDefine = checker->suppressNextFuncDefine;
             checker->suppressNextFuncDefine = false;

            // Function Name
             TypeInfo funcType = createType(TYPE_FUNCTION);
             // Setup signature
             
             // Capture the annotated return type when present. The
             // parser records a bare name for annotations it cannot
             // map to a kind, so a present name counts as annotation
             // even when kind is TYPE_UNKNOWN (see isTypesEqual).
             if (stmt->as.func_decl.returnType.kind != TYPE_UNKNOWN ||
                 stmt->as.func_decl.returnType.name) {
                 funcType.returnType = (TypeInfo*)malloc(sizeof(TypeInfo));
                 if (funcType.returnType) {
                     *funcType.returnType = duplicateType(stmt->as.func_decl.returnType);
                 }
             }
             // Record the parameter signature for structural checking.
             // Per-parameter annotations are retained by the parser in
             // the parallel paramTypes list ("" when unannotated);
             // annotated parameters get their real kind, the rest stay
             // TYPE_UNKNOWN (permissive). Arity is always exact.
             {
                 // Always record the array (even for zero params) so
                 // EXPR_CALL can enforce exact arity for every
                 // function, not just ones taking >= 1 argument.
                 int paramCount = stmt->as.func_decl.params ? stmt->as.func_decl.params->count : 0;
                 funcType.paramTypes = (TypeInfo*)calloc((size_t)(paramCount > 0 ? paramCount : 1), sizeof(TypeInfo));
                 if (funcType.paramTypes) {
                     funcType.paramCount = paramCount;
                     StringList* ptypes = stmt->as.func_decl.paramTypes;
                     for (int i = 0; i < paramCount; i++) {
                         if (ptypes && i < ptypes->count &&
                             ptypes->items[i] && ptypes->items[i][0] != '\0') {
                             funcType.paramTypes[i] = paramAnnotationType(ptypes->items[i]);
                         } else {
                             funcType.paramTypes[i] = createType(TYPE_UNKNOWN);
                         }
                     }
                 }
             }
             
             // Define function symbol in CURRENT scope (before entering body),
             // unless this decl is a method (see suppressDefine above):
             // methods are not bare symbols at runtime.
             if (!suppressDefine) {
                 defineSymbol(checker, stmt->as.func_decl.name, funcType);
             }
             // funcType itself is freed after the body check below:
             // its returnType (if annotated) becomes the context
             // STMT_RETURN matches against while checking the body.
             // defineSymbol deep-copies, so the symbol table owns an
             // independent signature either way.
             TypeInfo* savedReturnType = checker->currentReturnType;
             checker->currentReturnType = funcType.returnType;
             
             // Check trait bounds for generic parameters
             if (stmt->as.func_decl.genericBounds) {
                 StringList* bounds = stmt->as.func_decl.genericBounds;
                 for (int i=0; i < bounds->count; i++) {
                     const char* boundName = bounds->items[i];
                     if (boundName && strlen(boundName) > 0) {
                         TypeInfo traitInfo = resolveVariableType(checker, boundName);
                         if (traitInfo.kind == TYPE_UNKNOWN) {
                             char msg[128];
                             snprintf(msg, sizeof(msg), "Unknown trait '%s' in generic bound.", boundName);
                             error(checker, stmt->line, msg);
                         } else if (traitInfo.kind != TYPE_INTERFACE) {
                             char msg[128];
                             snprintf(msg, sizeof(msg), "'%s' is not a trait/interface.", boundName);
                             error(checker, stmt->line, msg);
                         }
                         freeTypeInfoMembers(traitInfo);
                     }
                 }
             }

             // Enter Body Scope
             beginScope(checker);
             
             // Define Parameters with their annotated types (when
             // recorded), so body checking sees parameter types too.
             if (stmt->as.func_decl.params) {
                 StringList* params = stmt->as.func_decl.params;
                 for (int i=0; i < params->count; i++) {
                     TypeInfo pt = (funcType.paramTypes && i < funcType.paramCount)
                         ? funcType.paramTypes[i] : createType(TYPE_UNKNOWN);
                     defineSymbol(checker, params->items[i], pt);
                 }
             }
             

             StmtList* body = stmt->as.func_decl.body;
             if (body) {
                 for(int i=0; i<body->count; i++) {
                     checkStmt(checker, body->items[i]);
                 }
             }

             checker->currentReturnType = savedReturnType;
             freeTypeInfoMembers(funcType);

             endScope(checker);
             break;
        }

        case STMT_CLASS_DECL: {
            TypeInfo classType = createType(TYPE_CLASS);
            if (stmt->as.class_decl.name) {
                classType.name = stmt->as.class_decl.name;
                classType.methods = stmt->as.class_decl.methods;
                defineSymbol(checker, stmt->as.class_decl.name, classType);
            }
            // Record the superclass (when named) for nominal
            // compatibility: subclass instances satisfy base slots.
            if (stmt->as.class_decl.name && stmt->as.class_decl.superclass &&
                stmt->as.class_decl.superclass->type == EXPR_VARIABLE) {
                registerClassSuper(checker, stmt->as.class_decl.name,
                                   stmt->as.class_decl.superclass->as.variable.name);
            }
            
            // Check generic bounds
            if (stmt->as.class_decl.genericBounds) {
                StringList* bounds = stmt->as.class_decl.genericBounds;
                for (int i=0; i < bounds->count; i++) {
                    const char* boundName = bounds->items[i];
                    if (boundName && strlen(boundName) > 0) {
                        TypeInfo traitInfo = resolveVariableType(checker, boundName);
                        if (traitInfo.kind != TYPE_INTERFACE) {
                            char msg[128];
                            snprintf(msg, sizeof(msg), "'%s' is not a valid trait for bound.", boundName);
                            error(checker, stmt->line, msg);
                        }
                    }
                }
            }
            
            // Methods (this-expressions inside take the enclosing
            // class name for nominal checking; restore after.)
            char* savedClassName = checker->currentClassName;
            checker->currentClassName = stmt->as.class_decl.name
                ? strdup(stmt->as.class_decl.name) : NULL;
            StmtList* methods = stmt->as.class_decl.methods;
            if (methods) {
                // Technically should enter class scope or handle 'this'
                // For now, just check method bodies. Methods must not
                // register as bare symbols (see suppressNextFuncDefine).
                for (int i=0; i < methods->count; i++) {
                     checker->suppressNextFuncDefine = true;
                     checkStmt(checker, methods->items[i]);
                     checker->suppressNextFuncDefine = false;
                }
            }
            free(checker->currentClassName);
            checker->currentClassName = savedClassName;
            
            // Interface/Trait Resolution
            StringList* interfaces = stmt->as.class_decl.interfaces;
            if (interfaces) {
                for (int i=0; i < interfaces->count; i++) {
                    const char* traitName = interfaces->items[i];
                    TypeInfo traitInfo = resolveVariableType(checker, traitName);
                    if (traitInfo.kind == TYPE_INTERFACE) {
                        StmtList* traitMethods = traitInfo.methods;
                        if (traitMethods) {
                            for (int t=0; t < traitMethods->count; t++) {
                                Stmt* tm = traitMethods->items[t];
                                if (tm->type == STMT_FUNC_DECL) {
                                    const char* reqName = tm->as.func_decl.name;
                                    bool found = false;
                                    if (methods) {
                                        for (int c=0; c < methods->count; c++) {
                                            Stmt* cm = methods->items[c];
                                            if (cm->type == STMT_FUNC_DECL && strcmp(cm->as.func_decl.name, reqName) == 0) {
                                                found = true;
                                                break;
                                            }
                                        }
                                    }
                                    if (!found) {
                                        char msg[256];
                                        snprintf(msg, sizeof(msg), "Class '%s' does not implement required trait method '%s' from trait '%s'.", stmt->as.class_decl.name, reqName, traitName);
                                        error(checker, stmt->line, msg);
                                    }
                                }
                            }
                        }
                    } else if (traitInfo.kind != TYPE_UNKNOWN) {
                         error(checker, stmt->line, "Implements clause must refer to a trait/interface.");
                    } else {
                         char msg[128];
                         snprintf(msg, sizeof(msg), "Unknown trait '%s' in implements clause.", traitName);
                         error(checker, stmt->line, msg);
                    }
                }
            }
            break;
        }

        case STMT_TRAIT_DECL: {
            TypeInfo traitType = createType(TYPE_INTERFACE); // Treat Trait as Interface for now
            if (stmt->as.trait_decl.name) {
                traitType.name = stmt->as.trait_decl.name;
                traitType.methods = stmt->as.trait_decl.methods;
                defineSymbol(checker, stmt->as.trait_decl.name, traitType);
            }
            
            StmtList* methods = stmt->as.trait_decl.methods;
            if (methods) {
                for (int i=0; i < methods->count; i++) {
                     checker->suppressNextFuncDefine = true;
                     checkStmt(checker, methods->items[i]);
                     checker->suppressNextFuncDefine = false;
                }
            }
            break;
        }

        case STMT_TYPE_ALIAS: {
            // Register type alias in the symbol table as the target type
            TypeInfo targetType = stmt->as.type_alias.targetType;
            if (stmt->as.type_alias.name) {
                // Note: a more advanced type checker would resolve targetType here.
                defineSymbol(checker, stmt->as.type_alias.name, targetType);
            }
            break;
        }

        case STMT_EXPRESSION:
            freeTypeInfoMembers(checkExpr(checker, stmt->as.expression.expression));
            break;

        case STMT_BLOCK:
            beginScope(checker);
            StmtList* list = stmt->as.block.statements;
            for (int i=0; i < list->count; i++) {
                checkStmt(checker, list->items[i]);
            }
            endScope(checker);
            break;
            
        case STMT_IF:
            freeTypeInfoMembers(checkExpr(checker, stmt->as.if_stmt.condition));
            // Expect Bool?
            // if (condType.kind != TYPE_BOOL) ...
            checkStmt(checker, stmt->as.if_stmt.then_branch);
            if (stmt->as.if_stmt.else_branch) checkStmt(checker, stmt->as.if_stmt.else_branch);
            break;
        
        case STMT_WHILE:
            freeTypeInfoMembers(checkExpr(checker, stmt->as.while_stmt.condition));
            checkStmt(checker, stmt->as.while_stmt.body);
            break;

        case STMT_FOR:
            if (stmt->as.for_stmt.initializer) checkStmt(checker, stmt->as.for_stmt.initializer);
            if (stmt->as.for_stmt.condition) freeTypeInfoMembers(checkExpr(checker, stmt->as.for_stmt.condition));
            if (stmt->as.for_stmt.increment) freeTypeInfoMembers(checkExpr(checker, stmt->as.for_stmt.increment));
            checkStmt(checker, stmt->as.for_stmt.body);
            break;
            
        case STMT_PRINT:
            freeTypeInfoMembers(checkExpr(checker, stmt->as.print.expression));
            break;

        case STMT_THROW: {
            // The thrown value may be of any type; just check it.
            freeTypeInfoMembers(checkExpr(checker, stmt->as.throw_stmt.value));
            break;
        }

        case STMT_RETURN: {
            TypeInfo retType;
            if (stmt->as.return_stmt.value) {
                retType = checkExpr(checker, stmt->as.return_stmt.value);
            } else {
                retType = createType(TYPE_VOID);
            }
            // Match against the enclosing function's declared return
            // type. No annotation (NULL context) or a dynamic/unknown
            // returned value is permissive. (This was the long-standing
            // TODO here; wiring checkTypes into execution made the gap
            // observable -- `func f() : int { return "s"; }` previously
            // executed unchecked.)
            //
            // Numeric leniency: INT and FLOAT are interchangeable here.
            // Literals are now typed by spelling and wholeness
            // (EXPR_LITERAL: 1 -> INT, 1.0/1.5 -> FLOAT), but the
            // runtime still has a single number type (double) and
            // several builtins report FLOAT returns (len, clock), so
            // strict matching would reject perfectly good programs
            // like `func f() : int { return len(x); }`. Returns
            // therefore check kinds structurally while treating the
            // numeric kinds as one type; assignment/call sites keep
            // the stricter INT-widens-to-FLOAT-only rule.
            if (checker->currentReturnType != NULL &&
                retType.kind != TYPE_UNKNOWN) {
                TypeInfo expected = *checker->currentReturnType;
                bool numericPair =
                    (expected.kind == TYPE_INT || expected.kind == TYPE_FLOAT) &&
                    (retType.kind == TYPE_INT || retType.kind == TYPE_FLOAT);
                if (!numericPair && !typesCompatible(checker, expected, retType)) {
                    error(checker, stmt->line, "Return type mismatch in return statement.");
                }
            }
            freeTypeInfoMembers(retType);
            break;
        }

        case STMT_INTENT_DECL: {
            TypeInfo intentType = createType(TYPE_FUNCTION);
            if (stmt->as.intent_decl.returnType.kind != TYPE_UNKNOWN) {
                intentType.returnType = (TypeInfo*)malloc(sizeof(TypeInfo));
                if (intentType.returnType) {
                    *intentType.returnType = duplicateType(stmt->as.intent_decl.returnType);
                }
            }
            // Define intent as a function-like symbol so calls work
            defineSymbol(checker, stmt->as.intent_decl.name, intentType);
            freeTypeInfoMembers(intentType);
            break;
        }

        case STMT_RESOLVER_DECL: {
            // Check if intent exists
            TypeInfo target = lookupSymbol(checker, stmt->as.resolver_decl.targetIntent);
            if (target.kind == TYPE_UNKNOWN) {
                 error(checker, stmt->line, "Resolver matches unknown intent.");
            }
            freeTypeInfoMembers(target);
            
            // Check body
            beginScope(checker);
            StmtList* body = stmt->as.resolver_decl.body;
            if (body) {
                for(int i=0; i<body->count; i++) {
                    checkStmt(checker, body->items[i]);
                }
            }
            endScope(checker);
            break;
        }

        case STMT_RESILIENT: {
            beginScope(checker);
            StmtList* body = stmt->as.resilient.body;
            if (body) {
                for(int i=0; i<body->count; i++) {
                     checkStmt(checker, body->items[i]);
                }
            }
            endScope(checker);

            if (stmt->as.resilient.recoveryBody) {
                beginScope(checker);
                if (stmt->as.resilient.recovery_var) {
                    defineSymbol(checker, stmt->as.resilient.recovery_var,
                                 createType(TYPE_UNKNOWN));
                }
                StmtList* recBody = stmt->as.resilient.recoveryBody;
                for(int i=0; i<recBody->count; i++) {
                     checkStmt(checker, recBody->items[i]);
                }
                endScope(checker);
            }
            break;
        }

        case STMT_POLICY_DECL: {
             // Just verify body for now
             beginScope(checker);
             StmtList* rules = stmt->as.policy_decl.rules;
             if (rules) {
                 for(int i=0; i<rules->count; i++) {
                     checkStmt(checker, rules->items[i]);
                 }
             }
             endScope(checker);
             break;
        }

        case STMT_NODE_DECL: {
            TypeInfo nodeType = createType(TYPE_CLASS); // Treat as class
            nodeType.name = stmt->as.node_decl.name;
            defineSymbol(checker, stmt->as.node_decl.name, nodeType);
            break;
        }

        case STMT_DISTRIBUTED_DECL: {
            TypeInfo distType = createType(TYPE_CLASS); // Treat as struct/class
            distType.name = stmt->as.distributed_decl.name;
            
            defineSymbol(checker, stmt->as.distributed_decl.name, distType);
            
            // Check fields
            beginScope(checker);
            StmtList* fields = stmt->as.distributed_decl.fields;
            if (fields) {
                for(int i=0; i<fields->count; i++) {
                    checkStmt(checker, fields->items[i]);
                }
            }
            endScope(checker);
            break;
        }

        case STMT_MODEL_DECL: {
            TypeInfo modelType = createType(TYPE_CLASS); // Treat as class
            modelType.name = stmt->as.model_decl.name;
            defineSymbol(checker, stmt->as.model_decl.name, modelType);
            
            beginScope(checker);
            StmtList* body = stmt->as.model_decl.body;
            if (body) {
                for(int i=0; i<body->count; i++) {
                     checkStmt(checker, body->items[i]);
                }
            }
            endScope(checker);
            break;
        }

        case STMT_QUANTUM_BLOCK: {
            beginScope(checker);
            StmtList* body = stmt->as.quantum_block.body;
            if (body) {
                for(int i=0; i<body->count; i++) {
                     checkStmt(checker, body->items[i]);
                }
            }
            endScope(checker);
            break;
        }

        case STMT_GPU_BLOCK: {
            beginScope(checker);
            StmtList* body = stmt->as.gpu_block.body;
            if (body) {
                for(int i=0; i<body->count; i++) {
                     checkStmt(checker, body->items[i]);
                }
            }
            endScope(checker);
            break;
        }

        case STMT_VERIFY: {
            beginScope(checker);
            StmtList* body = stmt->as.verify_stmt.body;
            if (body) {
                for(int i=0; i<body->count; i++) {
                     checkStmt(checker, body->items[i]);
                }
            }
            endScope(checker);
            break;
        }

        case STMT_CONTEXT_DECL: {
            TypeInfo contextType = createType(TYPE_CONTEXT);
            contextType.name = stmt->as.context_decl.name;
            defineSymbol(checker, stmt->as.context_decl.name, contextType);
            
            beginScope(checker);
            StmtList* layers = stmt->as.context_decl.layers;
            if (layers) {
                for(int i = 0; i < layers->count; i++) {
                     checkStmt(checker, layers->items[i]);
                }
            }
            endScope(checker);
            break;
        }

        case STMT_LAYER_DECL: {
            TypeInfo layerType = createType(TYPE_LAYER);
            layerType.name = stmt->as.layer_decl.name;
            defineSymbol(checker, stmt->as.layer_decl.name, layerType);

            beginScope(checker);
            StmtList* methods = stmt->as.layer_decl.methods;
            if (methods) {
                for(int i = 0; i < methods->count; i++) {
                     checker->suppressNextFuncDefine = true;
                     checkStmt(checker, methods->items[i]);
                     checker->suppressNextFuncDefine = false;
                }
            }
            endScope(checker);
            break;
        }

        default:
            break;
    }
}

// --- Public Entry Points ---

void initTypeChecker(TypeChecker *checker) {
    checker->errorCount = 0;
    checker->currentScope = NULL;
    checker->suppressNextFuncDefine = false;
    checker->currentReturnType = NULL;
    checker->currentClassName = NULL;
    checker->classNames = NULL;
    checker->classSupers = NULL;
    checker->classCount = 0;
    checker->classCapacity = 0;
    beginScope(checker); // Global Scope
    
    // Define Builtins
    
    // clock() -> Float
    TypeInfo clockType = createType(TYPE_FUNCTION);
    clockType.returnType = (TypeInfo*)malloc(sizeof(TypeInfo));
    if (clockType.returnType) *clockType.returnType = createType(TYPE_FLOAT);
    clockType.paramTypes = (TypeInfo*)calloc(1, sizeof(TypeInfo));
    clockType.paramCount = 0;
    defineSymbol(checker, "clock", clockType);
    freeTypeInfoMembers(clockType);

    // len(str) -> Number (Float in VM)
    TypeInfo lenType = createType(TYPE_FUNCTION);
    lenType.returnType = (TypeInfo*)malloc(sizeof(TypeInfo));
    if (lenType.returnType) *lenType.returnType = createType(TYPE_FLOAT);
    lenType.paramTypes = (TypeInfo*)calloc(1, sizeof(TypeInfo));
    if (lenType.paramTypes) lenType.paramTypes[0] = createType(TYPE_UNKNOWN);
    lenType.paramCount = 1;
    defineSymbol(checker, "len", lenType);
    freeTypeInfoMembers(lenType);
}

bool checkTypes(TypeChecker *checker, StmtList *statements) {
    if (!statements) return true;
    
    for (int i = 0; i < statements->count; i++) {
        checkStmt(checker, statements->items[i]);
    }
    
    return checker->errorCount == 0;
}

void freeTypeChecker(TypeChecker *checker) {
    while (checker->currentScope) {
        endScope(checker);
    }
    for (int i = 0; i < checker->classCount; i++) {
        free(checker->classNames[i]);
        free(checker->classSupers[i]);
    }
    free(checker->classNames);
    free(checker->classSupers);
    checker->classNames = NULL;
    checker->classSupers = NULL;
    checker->classCount = 0;
    checker->classCapacity = 0;
}

// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
// --------------------------------------------------

#include "../../include/compiler.h"
#include "../../include/vm.h"
#include "../../include/ast.h"
#include "../../include/object.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define COMPTIME_MAX_VARS 64
#define COMPTIME_MAX_STEPS 100000

typedef struct {
    const char* name;
    Value value;
} ComptimeVar;

typedef struct {
    ComptimeVar vars[COMPTIME_MAX_VARS];
    int varCount;
    bool hasReturned;
    Value returnValue;
    int steps;
    bool ok;
} ComptimeEnv;

static bool isComptimeTruthy(Value v) {
    return !(IS_NIL(v) || (IS_BOOL(v) && !AS_BOOL(v)));
}

static bool comptimeValuesEqual(Value a, Value b) {
    if (IS_NIL(a) && IS_NIL(b)) return true;
    if (IS_BOOL(a) && IS_BOOL(b)) return AS_BOOL(a) == AS_BOOL(b);
    if (IS_NUMBER(a) && IS_NUMBER(b)) return AS_NUMBER(a) == AS_NUMBER(b);
    if (IS_OBJ(a) && IS_OBJ(b)) {
        if (AS_OBJ(a) == AS_OBJ(b)) return true;
        if (IS_STRING(a) && IS_STRING(b)) {
            ObjString* sa = AS_STRING(a);
            ObjString* sb = AS_STRING(b);
            return sa->length == sb->length && memcmp(sa->chars, sb->chars, (size_t)sa->length) == 0;
        }
    }
    return false;
}

static Value evalComptimeExpr(ComptimeEnv* env, Expr* expr);

static void setComptimeVar(ComptimeEnv* env, const char* name, Value val, bool isDecl) {
    if (!name) return;
    if (!isDecl) {
        for (int i = env->varCount - 1; i >= 0; i--) {
            if (strcmp(env->vars[i].name, name) == 0) {
                env->vars[i].value = val;
                return;
            }
        }
    }
    if (env->varCount >= COMPTIME_MAX_VARS) {
        env->ok = false;
        return;
    }
    env->vars[env->varCount].name = name;
    env->vars[env->varCount].value = val;
    env->varCount++;
}

static Value evalComptimeExpr(ComptimeEnv* env, Expr* expr) {
    if (!expr || !env->ok) return NIL_VAL;
    if (++env->steps > COMPTIME_MAX_STEPS) {
        env->ok = false;
        return NIL_VAL;
    }

    switch (expr->type) {
        case EXPR_LITERAL:
            return expr->as.literal.value;
        case EXPR_GROUPING:
            return evalComptimeExpr(env, expr->as.grouping.expression);
        case EXPR_VARIABLE:
            for (int i = env->varCount - 1; i >= 0; i--) {
                if (strcmp(env->vars[i].name, expr->as.variable.name) == 0) {
                    return env->vars[i].value;
                }
            }
            env->ok = false;
            return NIL_VAL;
        case EXPR_ASSIGN: {
            Value v = evalComptimeExpr(env, expr->as.assign.value);
            if (!env->ok) return NIL_VAL;
            setComptimeVar(env, expr->as.assign.name, v, false);
            return v;
        }
        case EXPR_UNARY: {
            Value r = evalComptimeExpr(env, expr->as.unary.right);
            if (!env->ok || !expr->as.unary.operator) return NIL_VAL;
            if (strcmp(expr->as.unary.operator, "-") == 0 && IS_NUMBER(r)) {
                return NUMBER_VAL(-AS_NUMBER(r));
            }
            if (strcmp(expr->as.unary.operator, "!") == 0) {
                return BOOL_VAL(!isComptimeTruthy(r));
            }
            if (strcmp(expr->as.unary.operator, "~") == 0 && IS_NUMBER(r)) {
                int64_t n = (int64_t)AS_NUMBER(r);
                return NUMBER_VAL((double)(~n));
            }
            env->ok = false;
            return NIL_VAL;
        }
        case EXPR_LOGICAL: {
            Value l = evalComptimeExpr(env, expr->as.logical.left);
            if (!env->ok) return NIL_VAL;
            if (strcmp(expr->as.logical.operator, "&&") == 0) {
                return isComptimeTruthy(l) ? evalComptimeExpr(env, expr->as.logical.right) : l;
            }
            return isComptimeTruthy(l) ? l : evalComptimeExpr(env, expr->as.logical.right);
        }
        case EXPR_TERNARY: {
            Value cond = evalComptimeExpr(env, expr->as.ternary.condition);
            if (!env->ok) return NIL_VAL;
            return isComptimeTruthy(cond)
                ? evalComptimeExpr(env, expr->as.ternary.true_branch)
                : evalComptimeExpr(env, expr->as.ternary.false_branch);
        }
        case EXPR_BINARY: {
            Value l = evalComptimeExpr(env, expr->as.binary.left);
            Value r = evalComptimeExpr(env, expr->as.binary.right);
            if (!env->ok || !expr->as.binary.operator) return NIL_VAL;
            const char* op = expr->as.binary.operator;
            if (strcmp(op, "==") == 0) return BOOL_VAL(comptimeValuesEqual(l, r));
            if (strcmp(op, "!=") == 0) return BOOL_VAL(!comptimeValuesEqual(l, r));
            if (IS_NUMBER(l) && IS_NUMBER(r)) {
                double a = AS_NUMBER(l), b = AS_NUMBER(r);
                if (strcmp(op, "+") == 0) return NUMBER_VAL(a + b);
                if (strcmp(op, "-") == 0) return NUMBER_VAL(a - b);
                if (strcmp(op, "*") == 0) return NUMBER_VAL(a * b);
                if (strcmp(op, "/") == 0) {
                    if (b == 0.0) { env->ok = false; return NIL_VAL; }
                    return NUMBER_VAL(a / b);
                }
                if (strcmp(op, "%") == 0) {
                    if (b == 0.0) { env->ok = false; return NIL_VAL; }
                    return NUMBER_VAL(fmod(a, b));
                }
                if (strcmp(op, "**") == 0) return NUMBER_VAL(pow(a, b));
                if (strcmp(op, "<") == 0) return BOOL_VAL(a < b);
                if (strcmp(op, "<=") == 0) return BOOL_VAL(a <= b);
                if (strcmp(op, ">") == 0) return BOOL_VAL(a > b);
                if (strcmp(op, ">=") == 0) return BOOL_VAL(a >= b);
                if (strcmp(op, "&") == 0) return NUMBER_VAL((double)((uint32_t)(int64_t)a & (uint32_t)(int64_t)b));
                if (strcmp(op, "|") == 0) return NUMBER_VAL((double)((uint32_t)(int64_t)a | (uint32_t)(int64_t)b));
                if (strcmp(op, "^") == 0) return NUMBER_VAL((double)((uint32_t)(int64_t)a ^ (uint32_t)(int64_t)b));
            } else if (strcmp(op, "+") == 0 && IS_STRING(l) && IS_STRING(r)) {
                ObjString* a = AS_STRING(l);
                ObjString* b = AS_STRING(r);
                size_t len = (size_t)a->length + (size_t)b->length;
                char* buf = (char*)malloc(len + 1);
                if (!buf) { env->ok = false; return NIL_VAL; }
                memcpy(buf, a->chars, (size_t)a->length);
                memcpy(buf + a->length, b->chars, (size_t)b->length);
                buf[len] = '\0';
                ObjString* out = copyString(buf, (int)len);
                free(buf);
                return OBJ_VAL(out);
            }
            env->ok = false;
            return NIL_VAL;
        }
        default:
            env->ok = false;
            return NIL_VAL;
    }
}

static Value evalComptimeStmt(ComptimeEnv* env, Stmt* stmt);

static Value evalComptimeStmtList(ComptimeEnv* env, StmtList* stmts) {
    Value last = NIL_VAL;
    if (!stmts) return last;
    int savedVarCount = env->varCount;
    for (int i = 0; i < stmts->count && env->ok && !env->hasReturned; i++) {
        last = evalComptimeStmt(env, stmts->items[i]);
    }
    env->varCount = savedVarCount;
    return last;
}

static Value evalComptimeStmt(ComptimeEnv* env, Stmt* stmt) {
    if (!stmt || !env->ok || env->hasReturned) return NIL_VAL;
    if (++env->steps > COMPTIME_MAX_STEPS) {
        env->ok = false;
        return NIL_VAL;
    }

    switch (stmt->type) {
        case STMT_VAR_DECL: {
            Value v = stmt->as.var_decl.initializer
                ? evalComptimeExpr(env, stmt->as.var_decl.initializer)
                : NIL_VAL;
            if (env->ok) setComptimeVar(env, stmt->as.var_decl.name, v, true);
            return v;
        }
        case STMT_EXPRESSION:
            return evalComptimeExpr(env, stmt->as.expression.expression);
        case STMT_RETURN:
            env->returnValue = stmt->as.return_stmt.value
                ? evalComptimeExpr(env, stmt->as.return_stmt.value)
                : NIL_VAL;
            env->hasReturned = true;
            return env->returnValue;
        case STMT_BLOCK:
            return evalComptimeStmtList(env, stmt->as.block.statements);
        case STMT_IF: {
            Value cond = evalComptimeExpr(env, stmt->as.if_stmt.condition);
            if (!env->ok) return NIL_VAL;
            if (isComptimeTruthy(cond)) {
                return evalComptimeStmt(env, stmt->as.if_stmt.then_branch);
            } else if (stmt->as.if_stmt.else_branch) {
                return evalComptimeStmt(env, stmt->as.if_stmt.else_branch);
            }
            return NIL_VAL;
        }
        case STMT_WHILE: {
            Value last = NIL_VAL;
            while (env->ok && !env->hasReturned) {
                Value cond = evalComptimeExpr(env, stmt->as.while_stmt.condition);
                if (!env->ok || !isComptimeTruthy(cond)) break;
                last = evalComptimeStmt(env, stmt->as.while_stmt.body);
            }
            return last;
        }
        default:
            env->ok = false;
            return NIL_VAL;
    }
}

// evaluateComptime: Evaluates a StmtList at compile time and returns the resulting value.
Value evaluateComptime(StmtList* statements) {
    if (!statements || statements->count == 0) {
        return NIL_VAL;
    }

    ComptimeEnv env;
    memset(&env, 0, sizeof(env));
    env.ok = true;

    Value last = evalComptimeStmtList(&env, statements);
    if (!env.ok) {
        return NIL_VAL;
    }
    return env.hasReturned ? env.returnValue : last;
}

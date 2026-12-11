#include "../include/escape_analysis.h"
#include <string.h>

static bool exprContainsVar(Expr* expr, const char* varName) {
    if (!expr || !varName) return false;
    switch (expr->type) {
        case EXPR_VARIABLE:
            return expr->as.variable.name && strcmp(expr->as.variable.name, varName) == 0;
        case EXPR_ASSIGN:
            return (expr->as.assign.name && strcmp(expr->as.assign.name, varName) == 0) ||
                   exprContainsVar(expr->as.assign.value, varName);
        case EXPR_GROUPING:
            return exprContainsVar(expr->as.grouping.expression, varName);
        case EXPR_TERNARY:
            return exprContainsVar(expr->as.ternary.condition, varName) ||
                   exprContainsVar(expr->as.ternary.true_branch, varName) ||
                   exprContainsVar(expr->as.ternary.false_branch, varName);
        case EXPR_BINARY:
            return exprContainsVar(expr->as.binary.left, varName) || exprContainsVar(expr->as.binary.right, varName);
        case EXPR_LOGICAL:
            return exprContainsVar(expr->as.logical.left, varName) || exprContainsVar(expr->as.logical.right, varName);
        case EXPR_UNARY:
            return exprContainsVar(expr->as.unary.right, varName);
        case EXPR_CALL: {
            if (exprContainsVar(expr->as.call.callee, varName)) return true;
            if (expr->as.call.arguments) {
                for (int i = 0; i < expr->as.call.arguments->count; i++) {
                    if (exprContainsVar(expr->as.call.arguments->items[i], varName)) return true;
                }
            }
            return false;
        }
        case EXPR_NEW: {
            if (exprContainsVar(expr->as.new_expr.clazz, varName)) return true;
            if (expr->as.new_expr.args) {
                for (int i = 0; i < expr->as.new_expr.args->count; i++) {
                    if (exprContainsVar(expr->as.new_expr.args->items[i], varName)) return true;
                }
            }
            return false;
        }
        case EXPR_GET:
            return exprContainsVar(expr->as.get.object, varName);
        case EXPR_SET:
            return exprContainsVar(expr->as.set.object, varName) || exprContainsVar(expr->as.set.value, varName);
        case EXPR_INDEX:
            return exprContainsVar(expr->as.index.target, varName) || exprContainsVar(expr->as.index.index, varName);
        case EXPR_SET_INDEX:
            return exprContainsVar(expr->as.set_index.target, varName) ||
                   exprContainsVar(expr->as.set_index.index, varName) ||
                   exprContainsVar(expr->as.set_index.value, varName);
        case EXPR_LIST:
            if (expr->as.list.elements) {
                for (int i = 0; i < expr->as.list.elements->count; i++) {
                    if (exprContainsVar(expr->as.list.elements->items[i], varName)) return true;
                }
            }
            return false;
        case EXPR_DICTIONARY:
            if (expr->as.dictionary.pairs) {
                for (int i = 0; i < expr->as.dictionary.pairs->count; i++) {
                    if (exprContainsVar(expr->as.dictionary.pairs->items[i].key, varName) ||
                        exprContainsVar(expr->as.dictionary.pairs->items[i].value, varName)) return true;
                }
            }
            return false;
        case EXPR_TEMPLATE_LITERAL:
            if (expr->as.template_literal.parts) {
                for (int i = 0; i < expr->as.template_literal.parts->count; i++) {
                    if (exprContainsVar(expr->as.template_literal.parts->items[i], varName)) return true;
                }
            }
            return false;
        case EXPR_AWAIT:
            return exprContainsVar(expr->as.await_expr.expression, varName);
        case EXPR_SANITIZE:
            return exprContainsVar(expr->as.sanitize.value, varName);
        case EXPR_CRYPTO:
            return exprContainsVar(expr->as.crypto.value, varName);
        case EXPR_UNWRAP:
            return exprContainsVar(expr->as.unwrap.expression, varName);
        default:
            return false;
    }
}

static EscapeState maxEscape(EscapeState a, EscapeState b) {
    return (a > b) ? a : b;
}

static EscapeState scanExprForLambdaOrVar(Expr* expr, Expr* targetLambda, const char* varName);

static EscapeState scanStmtForLambdaOrVar(Stmt* stmt, Expr* targetLambda, const char* varName) {
    if (!stmt) return ESCAPE_NONE;
    EscapeState state = ESCAPE_NONE;
    switch (stmt->type) {
        case STMT_RETURN:
            if (stmt->as.return_stmt.value) {
                if ((targetLambda && stmt->as.return_stmt.value == targetLambda) ||
                    (varName && exprContainsVar(stmt->as.return_stmt.value, varName))) {
                    return ESCAPE_RETURN;
                }
                state = maxEscape(state, scanExprForLambdaOrVar(stmt->as.return_stmt.value, targetLambda, varName));
            }
            break;
        case STMT_VAR_DECL:
            if (stmt->as.var_decl.initializer) {
                if ((targetLambda && stmt->as.var_decl.initializer == targetLambda) ||
                    (varName && exprContainsVar(stmt->as.var_decl.initializer, varName))) {
                    return ESCAPE_ARGUMENT;
                }
                state = maxEscape(state, scanExprForLambdaOrVar(stmt->as.var_decl.initializer, targetLambda, varName));
            }
            break;
        case STMT_EXPRESSION:
            state = maxEscape(state, scanExprForLambdaOrVar(stmt->as.expression.expression, targetLambda, varName));
            break;
        case STMT_BLOCK:
            if (stmt->as.block.statements) {
                for (int i = 0; i < stmt->as.block.statements->count; i++) {
                    state = maxEscape(state, scanStmtForLambdaOrVar(stmt->as.block.statements->items[i], targetLambda, varName));
                }
            }
            break;
        case STMT_IF:
            state = maxEscape(state, scanStmtForLambdaOrVar(stmt->as.if_stmt.then_branch, targetLambda, varName));
            state = maxEscape(state, scanStmtForLambdaOrVar(stmt->as.if_stmt.else_branch, targetLambda, varName));
            break;
        case STMT_WHILE:
            state = maxEscape(state, scanStmtForLambdaOrVar(stmt->as.while_stmt.body, targetLambda, varName));
            break;
        case STMT_FOR:
            state = maxEscape(state, scanStmtForLambdaOrVar(stmt->as.for_stmt.body, targetLambda, varName));
            break;
        default:
            break;
    }
    return state;
}

static EscapeState scanExprForLambdaOrVar(Expr* expr, Expr* targetLambda, const char* varName) {
    if (!expr) return ESCAPE_NONE;
    switch (expr->type) {
        case EXPR_SET:
            if ((targetLambda && expr->as.set.value == targetLambda) ||
                (varName && exprContainsVar(expr->as.set.value, varName))) {
                return ESCAPE_HEAP;
            }
            break;
        case EXPR_SET_INDEX:
            if ((targetLambda && expr->as.set_index.value == targetLambda) ||
                (varName && exprContainsVar(expr->as.set_index.value, varName))) {
                return ESCAPE_HEAP;
            }
            break;
        case EXPR_ASSIGN:
            if ((targetLambda && expr->as.assign.value == targetLambda) ||
                (varName && exprContainsVar(expr->as.assign.value, varName))) {
                return ESCAPE_GLOBAL;
            }
            break;
        case EXPR_LIST:
            if (expr->as.list.elements) {
                for (int i = 0; i < expr->as.list.elements->count; i++) {
                    Expr* el = expr->as.list.elements->items[i];
                    if ((targetLambda && el == targetLambda) || (varName && exprContainsVar(el, varName))) {
                        return ESCAPE_HEAP;
                    }
                }
            }
            break;
        case EXPR_CALL:
            if (expr->as.call.arguments) {
                for (int i = 0; i < expr->as.call.arguments->count; i++) {
                    Expr* arg = expr->as.call.arguments->items[i];
                    if ((targetLambda && arg == targetLambda) || (varName && exprContainsVar(arg, varName))) {
                        return ESCAPE_ARGUMENT;
                    }
                }
            }
            break;
        default:
            break;
    }
    return ESCAPE_NONE;
}

EscapeState analyzeClosureEscape(Stmt* funcDecl) {
    if (!funcDecl || funcDecl->type != STMT_FUNC_DECL) return ESCAPE_NONE;

    // Non-static inner functions or functions returning closures can escape to heap/global
    StmtList* body = funcDecl->as.func_decl.body;
    if (body) {
        for (int i = 0; i < body->count; i++) {
            Stmt* s = body->items[i];
            if (!s) continue;
            if (s->type == STMT_RETURN && s->as.return_stmt.value &&
                s->as.return_stmt.value->type == EXPR_LAMBDA) {
                return ESCAPE_RETURN;
            }
            if (s->type == STMT_FUNC_DECL) {
                EscapeState inner = scanStmtForLambdaOrVar(s, NULL, s->as.func_decl.name);
                if (inner != ESCAPE_NONE) return inner;
                for (int j = 0; j < body->count; j++) {
                    EscapeState sState = scanStmtForLambdaOrVar(body->items[j], NULL, s->as.func_decl.name);
                    if (sState != ESCAPE_NONE) return sState;
                }
            }
        }
    }

    if (!funcDecl->as.func_decl.isStatic) {
        return ESCAPE_GLOBAL;
    }

    return ESCAPE_NONE;
}

EscapeState analyzeLambdaEscape(Expr* lambdaExpr, StmtList* enclosingBody) {
    if (!lambdaExpr || lambdaExpr->type != EXPR_LAMBDA || !enclosingBody) return ESCAPE_NONE;

    EscapeState state = ESCAPE_NONE;
    for (int i = 0; i < enclosingBody->count; i++) {
        state = maxEscape(state, scanStmtForLambdaOrVar(enclosingBody->items[i], lambdaExpr, NULL));
    }

    return state;
}

bool isClosureStackEligible(Stmt* funcDecl) {
    return analyzeClosureEscape(funcDecl) == ESCAPE_NONE;
}

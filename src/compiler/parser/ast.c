// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include "ast.h"
#include "memory.h"
#include <stdlib.h>
#include <string.h>

// AST allocation is GC-accounted to the global VM (see gc.h ownership rules).
extern VM vm;

// --- List Management Functions ---

ExprList *createExprList() {
  ExprList *list = ALLOCATE(&vm, ExprList, 1);
  list->items = NULL;
  list->count = 0;
  list->capacity = 0;
  return list;
}

void appendExpr(ExprList *list, Expr *expr) {
  if (list->capacity < list->count + 1) {
    int oldCap = list->capacity;
    list->capacity = GROW_CAPACITY(oldCap);
    list->items = GROW_ARRAY(&vm, Expr *, list->items, oldCap, list->capacity);
  }
  list->items[list->count++] = expr;
}

void freeExprList(ExprList *list) {
  if (list == NULL) return;
  for (int i = 0; i < list->count; i++) {
    freeExpr(list->items[i]);
  }
  FREE_ARRAY(&vm, Expr *, list->items, list->capacity);
  FREE(&vm, ExprList, list);
}

StmtList *createStmtList() {
  StmtList *list = ALLOCATE(&vm, StmtList, 1);
  list->items = NULL;
  list->count = 0;
  list->capacity = 0;
  return list;
}

void appendStmt(StmtList *list, Stmt *stmt) {
  if (list->capacity < list->count + 1) {
    int oldCap = list->capacity;
    list->capacity = GROW_CAPACITY(oldCap);
    list->items = GROW_ARRAY(&vm, Stmt *, list->items, oldCap, list->capacity);
  }
  list->items[list->count++] = stmt;
}

void freeStmtList(StmtList *list) {
  if (list == NULL) return;
  for (int i = 0; i < list->count; i++) {
    freeStmt(list->items[i]);
  }
  FREE_ARRAY(&vm, Stmt *, list->items, list->capacity);
  FREE(&vm, StmtList, list);
}

StringList *createStringList() {
  StringList *list = ALLOCATE(&vm, StringList, 1);
  list->items = NULL;
  list->count = 0;
  list->capacity = 0;
  return list;
}

void appendString(StringList *list, const char *str) {
  if (list->capacity < list->count + 1) {
    int oldCap = list->capacity;
    list->capacity = GROW_CAPACITY(oldCap);
    list->items = GROW_ARRAY(&vm, char *, list->items, oldCap, list->capacity);
  }
  list->items[list->count++] = strdup(str);
}

void freeStringList(StringList *list) {
  if (list == NULL) return;
  for (int i = 0; i < list->count; i++) {
    free(list->items[i]);
  }
  FREE_ARRAY(&vm, char *, list->items, list->capacity);
  FREE(&vm, StringList, list);
}

DictPairList *createDictPairList() {
  DictPairList *list = ALLOCATE(&vm, DictPairList, 1);
  list->items = NULL;
  list->count = 0;
  list->capacity = 0;
  return list;
}

void appendDictPair(DictPairList *list, Expr *key, Expr *value) {
  if (list->capacity < list->count + 1) {
    int oldCap = list->capacity;
    list->capacity = GROW_CAPACITY(oldCap);
    list->items = GROW_ARRAY(&vm, DictPair, list->items, oldCap, list->capacity);
  }
  list->items[list->count].key = key;
  list->items[list->count].value = value;
  list->count++;
}

void freeDictPairList(DictPairList *list) {
  if (list == NULL) return;
  for (int i = 0; i < list->count; i++) {
    freeExpr(list->items[i].key);
    freeExpr(list->items[i].value);
  }
  FREE_ARRAY(&vm, DictPair, list->items, list->capacity);
  FREE(&vm, DictPairList, list);
}

SwitchCaseList *createSwitchCaseList() {
  SwitchCaseList *list = ALLOCATE(&vm, SwitchCaseList, 1);
  list->items = NULL;
  list->count = 0;
  list->capacity = 0;
  return list;
}

void appendSwitchCase(SwitchCaseList *list, Expr *value, StmtList *statements) {
  if (list->capacity < list->count + 1) {
    int oldCap = list->capacity;
    list->capacity = GROW_CAPACITY(oldCap);
    list->items = GROW_ARRAY(&vm, SwitchCase, list->items, oldCap, list->capacity);
  }
  list->items[list->count].value = value;
  list->items[list->count].statements = statements;
  list->count++;
}

void freeSwitchCaseList(SwitchCaseList *list) {
  if (list == NULL) return;
  for (int i = 0; i < list->count; i++) {
    freeExpr(list->items[i].value);
    freeStmtList(list->items[i].statements);
  }
  FREE_ARRAY(&vm, SwitchCase, list->items, list->capacity);
  FREE(&vm, SwitchCaseList, list);
}

// --- Expression Creation Functions ---

static Expr *allocExpr(ExprType type, int line, int column) {
  Expr *expr = ALLOCATE(&vm, Expr, 1);
  memset(expr, 0, sizeof(Expr));
  expr->type = type;
  expr->line = line;
  expr->column = column;
  expr->inferredType.kind = TYPE_UNKNOWN;
  return expr;
}

static Stmt *allocStmt(StmtType type, int line, int column) {
  Stmt *stmt = ALLOCATE(&vm, Stmt, 1);
  memset(stmt, 0, sizeof(Stmt));
  stmt->type = type;
  stmt->line = line;
  stmt->column = column;
  return stmt;
}

static void freeTypeInfoFields(TypeInfo *type) {
  if (!type) return;
  if (type->name) {
    free(type->name);
    type->name = NULL;
  }
  if (type->returnType) {
    freeTypeInfoFields(type->returnType);
    free(type->returnType);
    type->returnType = NULL;
  }
  if (type->paramTypes) {
    for (int i = 0; i < type->paramCount; i++) {
      freeTypeInfoFields(&type->paramTypes[i]);
    }
    free(type->paramTypes);
    type->paramTypes = NULL;
  }
}

Expr *createBinaryExpr(Expr *left, const char *op, Expr *right, int line,
                       int column) {
  Expr *expr = allocExpr(EXPR_BINARY, line, column);
  expr->as.binary.left = left;
  expr->as.binary.operator = op ? strdup(op) : NULL;
  expr->as.binary.right = right;
  return expr;
}

Expr *createUnaryExpr(const char *op, Expr *right, int line, int column) {
  Expr *expr = allocExpr(EXPR_UNARY, line, column);
  expr->as.unary.operator = op ? strdup(op) : NULL;
  expr->as.unary.right = right;
  return expr;
}

Expr *createLiteralExpr(Value value, int line, int column) {
  Expr *expr = allocExpr(EXPR_LITERAL, line, column);
  expr->as.literal.value = value;
  expr->as.literal.isFloatLiteral = false;
  return expr;
}

Expr *createGroupingExpr(Expr *expression, int line, int column) {
  Expr *expr = allocExpr(EXPR_GROUPING, line, column);
  expr->as.grouping.expression = expression;
  return expr;
}

Expr *createVariableExpr(const char *name, int line, int column) {
  Expr *expr = allocExpr(EXPR_VARIABLE, line, column);
  expr->as.variable.name = name ? strdup(name) : NULL;
  return expr;
}

Expr *createAssignExpr(const char *name, Expr *value, int line, int column) {
  Expr *expr = allocExpr(EXPR_ASSIGN, line, column);
  expr->as.assign.name = name ? strdup(name) : NULL;
  expr->as.assign.value = value;
  return expr;
}

Expr *createLogicalExpr(Expr *left, const char *op, Expr *right, int line,
                        int column) {
  Expr *expr = allocExpr(EXPR_LOGICAL, line, column);
  expr->as.logical.left = left;
  expr->as.logical.operator = op ? strdup(op) : NULL;
  expr->as.logical.right = right;
  return expr;
}

Expr *createCallExpr(Expr *callee, ExprList *arguments, int line, int column) {
  Expr *expr = allocExpr(EXPR_CALL, line, column);
  expr->as.call.callee = callee;
  expr->as.call.arguments = arguments;
  return expr;
}

Expr *createGetExpr(Expr *object, const char *name, int line, int column) {
  Expr *expr = allocExpr(EXPR_GET, line, column);
  expr->as.get.object = object;
  expr->as.get.name = name ? strdup(name) : NULL;
  return expr;
}

Expr *createSetExpr(Expr *object, const char *name, Expr *value, int line,
                    int column) {
  Expr *expr = allocExpr(EXPR_SET, line, column);
  expr->as.set.object = object;
  expr->as.set.name = name ? strdup(name) : NULL;
  expr->as.set.value = value;
  return expr;
}

Expr *createIndexExpr(Expr *target, Expr *index, int line, int column) {
  Expr *expr = allocExpr(EXPR_INDEX, line, column);
  expr->as.index.target = target;
  expr->as.index.index = index;
  return expr;
}

Expr *createSetIndexExpr(Expr *target, Expr *index, Expr *value, int line, int column) {
  Expr *expr = allocExpr(EXPR_SET_INDEX, line, column);
  expr->as.set_index.target = target;
  expr->as.set_index.index = index;
  expr->as.set_index.value = value;
  return expr;
}

Expr *createListExpr(ExprList *elements, int line, int column) {
  Expr *expr = allocExpr(EXPR_LIST, line, column);
  expr->as.list.elements = elements;
  return expr;
}

Expr *createSafeGetExpr(Expr *object, const char *name, int line, int column) {
  Expr *expr = allocExpr(EXPR_SAFE_GET, line, column);
  expr->as.safe_get.object = object;
  expr->as.safe_get.name = name ? strdup(name) : NULL;
  return expr;
}

Expr *createSafeIndexExpr(Expr *target, Expr *index, int line, int column) {
  Expr *expr = allocExpr(EXPR_SAFE_INDEX, line, column);
  expr->as.safe_index.target = target;
  expr->as.safe_index.index = index;
  return expr;
}

Expr *createSafeInvokeExpr(Expr *object, const char *name, ExprList *arguments, int line, int column) {
  Expr *expr = allocExpr(EXPR_SAFE_INVOKE, line, column);
  expr->as.safe_invoke.object = object;
  expr->as.safe_invoke.name = name ? strdup(name) : NULL;
  expr->as.safe_invoke.arguments = arguments;
  return expr;
}

Expr *createCoalesceExpr(Expr *left, Expr *right, int line, int column) {
  Expr *expr = allocExpr(EXPR_COALESCE, line, column);
  expr->as.coalesce.left = left;
  expr->as.coalesce.right = right;
  return expr;
}

Expr *createDictionaryExpr(DictPairList *pairs, int line, int column) {
  Expr *expr = allocExpr(EXPR_DICTIONARY, line, column);
  expr->as.dictionary.pairs = pairs;
  return expr;
}

Expr *createTernaryExpr(Expr *cond, Expr *true_br, Expr *false_br, int line,
                        int column) {
  Expr *expr = allocExpr(EXPR_TERNARY, line, column);
  expr->as.ternary.condition = cond;
  expr->as.ternary.true_branch = true_br;
  expr->as.ternary.false_branch = false_br;
  return expr;
}

Expr *createLambdaExpr(StringList *params, StmtList *body, int line,
                       int column) {
  Expr *expr = allocExpr(EXPR_LAMBDA, line, column);
  expr->as.lambda.params = params;
  expr->as.lambda.body = body;
  return expr;
}

Expr *createAwaitExpr(Expr *expression, int line, int column) {
  Expr *expr = allocExpr(EXPR_AWAIT, line, column);
  expr->as.await_expr.expression = expression;
  return expr;
}

Expr *createThisExpr(int line, int column) {
  return allocExpr(EXPR_THIS, line, column);
}

Expr *createSuperExpr(const char *method, int line, int column) {
  Expr *expr = allocExpr(EXPR_SUPER, line, column);
  expr->as.super_expr.method = method ? strdup(method) : NULL;
  return expr;
}

Expr *createNewExpr(Expr *clazz, ExprList *args, int line, int column) {
  Expr *expr = allocExpr(EXPR_NEW, line, column);
  expr->as.new_expr.clazz = clazz;
  expr->as.new_expr.args = args;
  return expr;
}

Expr *createSanitizeExpr(Expr *value, int line, int column) {
  Expr *expr = allocExpr(EXPR_SANITIZE, line, column);
  expr->as.sanitize.value = value;
  return expr;
}

Expr *createCryptoExpr(Expr *val, bool isEncrypt, int line, int column) {
  Expr *expr = allocExpr(EXPR_CRYPTO, line, column);
  expr->as.crypto.value = val;
  expr->as.crypto.isEncrypt = isEncrypt;
  return expr;
}

Expr *createUnwrapExpr(Expr *expression, int line, int column) {
  Expr *expr = allocExpr(EXPR_UNWRAP, line, column);
  expr->as.unwrap.expression = expression;
  return expr;
}

Expr *createTemplateLiteralExpr(ExprList *parts, int line, int column) {
  Expr *expr = allocExpr(EXPR_TEMPLATE_LITERAL, line, column);
  expr->as.template_literal.parts = parts;
  return expr;
}

Expr *createComptimeExpr(StmtList *body, int line, int column) {
  Expr *expr = allocExpr(EXPR_COMPTIME, line, column);
  expr->as.comptime_expr.body = body;
  return expr;
}

Expr *createActorSendExpr(Expr *receiver, Expr *message, int line, int column) {
  Expr *expr = allocExpr(EXPR_ACTOR_SEND, line, column);
  expr->as.actor_send.receiver = receiver;
  expr->as.actor_send.message = message;
  return expr;
}

Expr *createActorRequestExpr(Expr *receiver, Expr *message, int line, int column) {
  Expr *expr = allocExpr(EXPR_ACTOR_REQUEST, line, column);
  expr->as.actor_request.receiver = receiver;
  expr->as.actor_request.message = message;
  return expr;
}

// --- Statement Creation Functions ---

Stmt *createExpressionStmt(Expr *expression, int line, int column) {
  Stmt *stmt = allocStmt(STMT_EXPRESSION, line, column);
  stmt->as.expression.expression = expression;
  return stmt;
}

Stmt *createVarDeclStmt(const char *name, Expr *init, bool is_const, bool isTemporal, int ttl, int line, int column) {
  Stmt *stmt = allocStmt(STMT_VAR_DECL, line, column);
  stmt->as.var_decl.name = name ? strdup(name) : NULL;
  stmt->as.var_decl.initializer = init;
  stmt->as.var_decl.is_const = is_const;
  stmt->as.var_decl.type = (TypeInfo){TYPE_UNKNOWN, NULL, NULL, NULL, 0, false, NULL};
  stmt->as.var_decl.isTemporal = isTemporal;
  stmt->as.var_decl.ttl = ttl;
  stmt->as.var_decl.isStatic = false;
  return stmt;
}

Stmt *createTypeAliasDeclStmt(const char *name, TypeInfo targetType, int line, int column) {
  Stmt *stmt = allocStmt(STMT_TYPE_ALIAS, line, column);
  stmt->as.type_alias.name = name ? strdup(name) : NULL;
  stmt->as.type_alias.targetType = targetType;
  return stmt;
}

Stmt *createTraitDeclStmt(const char *name, StmtList *methods, int line, int column) {
  Stmt *stmt = allocStmt(STMT_TRAIT_DECL, line, column);
  stmt->as.trait_decl.name = name ? strdup(name) : NULL;
  stmt->as.trait_decl.methods = methods;
  return stmt;
}

Stmt *createActorDeclStmt(const char *name, StmtList *fields, StmtList *receives, int line, int column) {
  Stmt *stmt = allocStmt(STMT_ACTOR_DECL, line, column);
  stmt->as.actor_decl.name = name ? strdup(name) : NULL;
  stmt->as.actor_decl.fields = fields;
  stmt->as.actor_decl.receives = receives;
  return stmt;
}

Stmt *createReceiveStmt(const char *messageType, const char *messageVar, StmtList *body, TypeInfo returnType, int line, int column) {
  Stmt *stmt = allocStmt(STMT_RECEIVE, line, column);
  stmt->as.receive_stmt.messageType = messageType ? strdup(messageType) : NULL;
  stmt->as.receive_stmt.messageVar = messageVar ? strdup(messageVar) : NULL;
  stmt->as.receive_stmt.body = body;
  stmt->as.receive_stmt.returnType = returnType;
  return stmt;
}

Stmt *createFuncDeclStmt(const char *name, StringList *params, StmtList *body,
                         bool isAsync, AccessLevel access, bool isStatic, bool isAbstract, Expr *contextCondition, StringList *genericParams, StringList *genericBounds, int line, int column) {
  Stmt *stmt = allocStmt(STMT_FUNC_DECL, line, column);
  stmt->as.func_decl.name = name ? strdup(name) : NULL;
  stmt->as.func_decl.params = params;
  stmt->as.func_decl.body = body;
  stmt->as.func_decl.isAsync = isAsync; 
  stmt->as.func_decl.access = access;
  stmt->as.func_decl.isStatic = isStatic;
  stmt->as.func_decl.isAbstract = isAbstract;
  stmt->as.func_decl.contextCondition = contextCondition;
  stmt->as.func_decl.genericParams = genericParams;
  stmt->as.func_decl.genericBounds = genericBounds;
  stmt->as.func_decl.returnType = (TypeInfo){TYPE_UNKNOWN, NULL, NULL, NULL, 0, false, NULL};
  return stmt;
}

Stmt *createClassDeclStmt(const char *name, Expr *super,
                          StringList *interfaces, StmtList *methods, StringList *genericParams, StringList *genericBounds, int line, int column) {
  Stmt *stmt = allocStmt(STMT_CLASS_DECL, line, column);
  stmt->as.class_decl.name = name ? strdup(name) : NULL;
  stmt->as.class_decl.superclass = super;
  stmt->as.class_decl.interfaces = interfaces;
  stmt->as.class_decl.methods = methods;
  stmt->as.class_decl.genericParams = genericParams;
  stmt->as.class_decl.genericBounds = genericBounds;
  return stmt;
}

Stmt *createInterfaceDeclStmt(const char *name, StmtList *methods, int line, int column) {
  Stmt *stmt = allocStmt(STMT_INTERFACE_DECL, line, column);
  stmt->as.interface_decl.name = name ? strdup(name) : NULL;
  stmt->as.interface_decl.methods = methods;
  return stmt;
}

Stmt *createUseDeclStmt(StringList *modules, int line, int column) {
  Stmt *stmt = allocStmt(STMT_USE_DECL, line, column);
  stmt->as.use_decl.modules = modules;
  return stmt;
}

Stmt *createIfStmt(Expr *cond, Stmt *then_br, Stmt *else_br, int line,
                   int column) {
  Stmt *stmt = allocStmt(STMT_IF, line, column);
  stmt->as.if_stmt.condition = cond;
  stmt->as.if_stmt.then_branch = then_br;
  stmt->as.if_stmt.else_branch = else_br;
  return stmt;
}

Stmt *createWhileStmt(Expr *cond, Stmt *body, int line, int column) {
  Stmt *stmt = allocStmt(STMT_WHILE, line, column);
  stmt->as.while_stmt.condition = cond;
  stmt->as.while_stmt.body = body;
  return stmt;
}

Stmt *createForStmt(Stmt *init, Expr *cond, Expr *incr, Stmt *body, int line,
                    int column) {
  Stmt *stmt = allocStmt(STMT_FOR, line, column);
  stmt->as.for_stmt.initializer = init;
  stmt->as.for_stmt.condition = cond;
  stmt->as.for_stmt.increment = incr;
  stmt->as.for_stmt.body = body;
  return stmt;
}

Stmt *createReturnStmt(Expr *value, int line, int column) {
  Stmt *stmt = allocStmt(STMT_RETURN, line, column);
  stmt->as.return_stmt.value = value;
  return stmt;
}

Stmt *createBlockStmt(StmtList *statements, int line, int column) {
  Stmt *stmt = allocStmt(STMT_BLOCK, line, column);
  stmt->as.block.statements = statements;
  return stmt;
}

Stmt *createBreakStmt(int line, int column) {
  return allocStmt(STMT_BREAK, line, column);
}

Stmt *createContinueStmt(int line, int column) {
  return allocStmt(STMT_CONTINUE, line, column);
}

Stmt *createSwitchStmt(Expr *value, SwitchCaseList *cases, StmtList *def,
                       int line, int column) {
  Stmt *stmt = allocStmt(STMT_SWITCH, line, column);
  stmt->as.switch_stmt.value = value;
  stmt->as.switch_stmt.cases = cases;
  stmt->as.switch_stmt.default_case = def;
  return stmt;
}

Stmt *createTryCatchStmt(StmtList *try_blk, const char *catch_var,
                         StmtList *catch_blk, StmtList *finally_blk, int line,
                         int column) {
  Stmt *stmt = allocStmt(STMT_TRY_CATCH, line, column);
  stmt->as.try_catch.try_block = try_blk;
  stmt->as.try_catch.catch_var = catch_var ? strdup(catch_var) : NULL;
  stmt->as.try_catch.catch_block = catch_blk;
  stmt->as.try_catch.finally_block = finally_blk;
  return stmt;
}

Stmt *createThrowStmt(Expr *value, int line, int column) {
  Stmt *stmt = allocStmt(STMT_THROW, line, column);
  stmt->as.throw_stmt.value = value;
  return stmt;
}

Stmt *createPrintStmt(Expr *expression, int line, int column) {
  Stmt *stmt = allocStmt(STMT_PRINT, line, column);
  stmt->as.print.expression = expression;
  return stmt;
}

Stmt *createExternDeclStmt(const char *libPath, const char *symName, const char *name, StringList *params, int line, int column) {
  Stmt *stmt = allocStmt(STMT_EXTERN_DECL, line, column);
  stmt->as.extern_decl.libraryPath = libPath ? strdup(libPath) : NULL;
  stmt->as.extern_decl.symbolName = symName ? strdup(symName) : NULL;
  stmt->as.extern_decl.name = name ? strdup(name) : NULL;
  stmt->as.extern_decl.params = params;
  return stmt;
}

Stmt *createIntentDeclStmt(const char *name, StringList *params, TypeInfo returnType, int line, int column) {
  Stmt *stmt = allocStmt(STMT_INTENT_DECL, line, column);
  stmt->as.intent_decl.name = name ? strdup(name) : NULL;
  stmt->as.intent_decl.params = params;
  stmt->as.intent_decl.returnType = returnType;
  return stmt;
}

Stmt *createResolverDeclStmt(const char *name, const char *targetIntent, StmtList *body, ExprList *patterns, int line, int column) {
  Stmt *stmt = allocStmt(STMT_RESOLVER_DECL, line, column);
  stmt->as.resolver_decl.name = name ? strdup(name) : NULL;
  stmt->as.resolver_decl.targetIntent = targetIntent ? strdup(targetIntent) : NULL;
  stmt->as.resolver_decl.body = body;
  stmt->as.resolver_decl.patterns = patterns;
  return stmt;
}

Stmt *createResilientStmt(StmtList *body, const char *strategy, int retryCount, StmtList *recoveryBody, const char *recovery_var, int line, int column) {
  Stmt *stmt = allocStmt(STMT_RESILIENT, line, column);
  stmt->as.resilient.body = body;
  stmt->as.resilient.strategy = strategy ? strdup(strategy) : NULL;
  stmt->as.resilient.retryCount = retryCount;
  stmt->as.resilient.recoveryBody = recoveryBody;
  stmt->as.resilient.recovery_var = recovery_var ? strdup(recovery_var) : NULL;
  return stmt;
}

Stmt *createPolicyDeclStmt(const char *policyName, const char *target, StmtList *rules, int line, int column) {
  Stmt *stmt = allocStmt(STMT_POLICY_DECL, line, column);
  stmt->as.policy_decl.policyName = policyName ? strdup(policyName) : NULL;
  stmt->as.policy_decl.target = target ? strdup(target) : NULL;
  stmt->as.policy_decl.rules = rules;
  return stmt;
}

Stmt *createNodeDeclStmt(const char *name, StringList *capabilities, int line, int column) {
  Stmt *stmt = allocStmt(STMT_NODE_DECL, line, column);
  stmt->as.node_decl.name = name ? strdup(name) : NULL;
  stmt->as.node_decl.capabilities = capabilities;
  return stmt;
}

Stmt *createDistributedDeclStmt(const char *name, StmtList *fields, int line, int column) {
  Stmt *stmt = allocStmt(STMT_DISTRIBUTED_DECL, line, column);
  stmt->as.distributed_decl.name = name ? strdup(name) : NULL;
  stmt->as.distributed_decl.fields = fields;
  return stmt;
}

Stmt *createModelDeclStmt(const char *name, const char *architecture, StmtList *body, int line, int column) {
  Stmt *stmt = allocStmt(STMT_MODEL_DECL, line, column);
  stmt->as.model_decl.name = name ? strdup(name) : NULL;
  stmt->as.model_decl.architecture = architecture ? strdup(architecture) : NULL;
  stmt->as.model_decl.body = body;
  return stmt;
}

Stmt *createQuantumBlockStmt(StmtList *body, int line, int column) {
  Stmt *stmt = allocStmt(STMT_QUANTUM_BLOCK, line, column);
  stmt->as.quantum_block.body = body;
  return stmt;
}

Stmt *createGPUBlockStmt(const char *kernelName, StmtList *body, int line, int column) {
  Stmt *stmt = allocStmt(STMT_GPU_BLOCK, line, column);
  stmt->as.gpu_block.kernelName = kernelName ? strdup(kernelName) : NULL;
  stmt->as.gpu_block.body = body;
  return stmt;
}

Stmt *createVerifyStmt(const char *identityName, StmtList *body, int line, int column) {
  Stmt *stmt = allocStmt(STMT_VERIFY, line, column);
  stmt->as.verify_stmt.identityName = identityName ? strdup(identityName) : NULL;
  stmt->as.verify_stmt.body = body;
  return stmt;
}
Stmt *createTensorDeclStmt(const char *name, const char *dataType, int *dims, int dimCount, Expr *initializer, int line, int column) {
  Stmt *stmt = allocStmt(STMT_TENSOR_DECL, line, column);
  stmt->as.tensor_decl.name = name ? strdup(name) : NULL;
  stmt->as.tensor_decl.dataType = dataType ? strdup(dataType) : NULL;
  stmt->as.tensor_decl.dimCount = (dimCount > 0 && dims != NULL) ? dimCount : 0;
  if (stmt->as.tensor_decl.dimCount > 0) {
    stmt->as.tensor_decl.dims = ALLOCATE(&vm, int, stmt->as.tensor_decl.dimCount);
    memcpy(stmt->as.tensor_decl.dims, dims, sizeof(int) * (size_t)stmt->as.tensor_decl.dimCount);
  } else {
    stmt->as.tensor_decl.dims = NULL;
  }
  stmt->as.tensor_decl.initializer = initializer;
  return stmt;
}

Stmt *createContextDeclStmt(const char *name, StmtList *layers, int line, int column) {
  Stmt *stmt = allocStmt(STMT_CONTEXT_DECL, line, column);
  stmt->as.context_decl.name = name ? strdup(name) : NULL;
  stmt->as.context_decl.layers = layers;
  return stmt;
}

Stmt *createLayerDeclStmt(const char *name, StmtList *methods, int line, int column) {
  Stmt *stmt = allocStmt(STMT_LAYER_DECL, line, column);
  stmt->as.layer_decl.name = name ? strdup(name) : NULL;
  stmt->as.layer_decl.methods = methods;
  return stmt;
}

Stmt *createActivateStmt(Expr *contextExpr, StmtList *body, int line, int column) {
  Stmt *stmt = allocStmt(STMT_ACTIVATE, line, column);
  stmt->as.activate_stmt.contextExpr = contextExpr;
  stmt->as.activate_stmt.body = body;
  return stmt;
}

Stmt *createUIAppStmt(const char *name, StmtList *body, int line, int column) {
  Stmt *stmt = allocStmt(STMT_UI_APP, line, column);
  stmt->as.ui_app.name = name ? strdup(name) : NULL;
  stmt->as.ui_app.body = body;
  return stmt;
}

Stmt *createUIWindowStmt(const char *name, StmtList *body, int line, int column) {
  Stmt *stmt = allocStmt(STMT_UI_WINDOW, line, column);
  stmt->as.ui_window.name = name ? strdup(name) : NULL;
  stmt->as.ui_window.body = body;
  return stmt;
}

Stmt *createUIComponentStmt(const char *tag, DictPairList *props, StmtList *children, int line, int column) {
  Stmt *stmt = allocStmt(STMT_UI_COMPONENT, line, column);
  stmt->as.ui_component.tag = tag ? strdup(tag) : NULL;
  stmt->as.ui_component.props = props;
  stmt->as.ui_component.children = children;
  return stmt;
}

Stmt *createUIStateStmt(const char *name, Expr *initializer, int line, int column) {
  Stmt *stmt = allocStmt(STMT_UI_STATE, line, column);
  stmt->as.ui_state.name = name ? strdup(name) : NULL;
  stmt->as.ui_state.initializer = initializer;
  return stmt;
}

Stmt *createUIActionStmt(const char *name, StmtList *body, int line, int column) {
  Stmt *stmt = allocStmt(STMT_UI_ACTION, line, column);
  stmt->as.ui_action.name = name ? strdup(name) : NULL;
  stmt->as.ui_action.body = body;
  return stmt;
}

// --- Free Functions ---

void freeExpr(Expr *expr) {
  if (!expr)
    return;

  switch (expr->type) {
  case EXPR_BINARY:
    freeExpr(expr->as.binary.left);
    free(expr->as.binary.operator);
    freeExpr(expr->as.binary.right);
    break;
  case EXPR_UNARY:
    free(expr->as.unary.operator);
    freeExpr(expr->as.unary.right);
    break;
  case EXPR_LITERAL:
    // Value is managed separately
    break;
  case EXPR_GROUPING:
    freeExpr(expr->as.grouping.expression);
    break;
  case EXPR_VARIABLE:
    free(expr->as.variable.name);
    break;
  case EXPR_ASSIGN:
    free(expr->as.assign.name);
    freeExpr(expr->as.assign.value);
    break;
  case EXPR_LOGICAL:
    freeExpr(expr->as.logical.left);
    free(expr->as.logical.operator);
    freeExpr(expr->as.logical.right);
    break;
  case EXPR_CALL:
    freeExpr(expr->as.call.callee);
    freeExprList(expr->as.call.arguments);
    break;
  case EXPR_GET:
    freeExpr(expr->as.get.object);
    free(expr->as.get.name);
    break;
  case EXPR_SET:
    freeExpr(expr->as.set.object);
    free(expr->as.set.name);
    freeExpr(expr->as.set.value);
    break;
  case EXPR_INDEX:
    freeExpr(expr->as.index.target);
    freeExpr(expr->as.index.index);
    break;
  case EXPR_SET_INDEX:
    freeExpr(expr->as.set_index.target);
    freeExpr(expr->as.set_index.index);
    freeExpr(expr->as.set_index.value);
    break;
  case EXPR_LIST:
    freeExprList(expr->as.list.elements);
    break;
  case EXPR_SAFE_GET:
    freeExpr(expr->as.safe_get.object);
    free(expr->as.safe_get.name);
    break;
  case EXPR_SAFE_INDEX:
    freeExpr(expr->as.safe_index.target);
    freeExpr(expr->as.safe_index.index);
    break;
  case EXPR_SAFE_INVOKE:
    freeExpr(expr->as.safe_invoke.object);
    free(expr->as.safe_invoke.name);
    freeExprList(expr->as.safe_invoke.arguments);
    break;
  case EXPR_COALESCE:
    freeExpr(expr->as.coalesce.left);
    freeExpr(expr->as.coalesce.right);
    break;
  case EXPR_DICTIONARY:
    freeDictPairList(expr->as.dictionary.pairs);
    break;
  case EXPR_TERNARY:
    freeExpr(expr->as.ternary.condition);
    freeExpr(expr->as.ternary.true_branch);
    freeExpr(expr->as.ternary.false_branch);
    break;
  case EXPR_LAMBDA:
    freeStringList(expr->as.lambda.params);
    freeStmtList(expr->as.lambda.body);
    break;
  case EXPR_AWAIT:
    freeExpr(expr->as.await_expr.expression);
    break;
  case EXPR_THIS:
    // Nothing to free
    break;
  case EXPR_SUPER:
    if (expr->as.super_expr.method) free(expr->as.super_expr.method);
    break;
  case EXPR_NEW:
    freeExpr(expr->as.new_expr.clazz);
    if(expr->as.new_expr.args) freeExprList(expr->as.new_expr.args);
    break;
  case EXPR_SANITIZE:
    freeExpr(expr->as.sanitize.value);
    break;
  case EXPR_CRYPTO:
    freeExpr(expr->as.crypto.value);
    break;
  case EXPR_UNWRAP:
    freeExpr(expr->as.unwrap.expression);
    break;
  case EXPR_TEMPLATE_LITERAL:
    if (expr->as.template_literal.parts) freeExprList(expr->as.template_literal.parts);
    break;
  case EXPR_COMPTIME:
    if (expr->as.comptime_expr.body) freeStmtList(expr->as.comptime_expr.body);
    break;
  case EXPR_ACTOR_SEND:
    freeExpr(expr->as.actor_send.receiver);
    freeExpr(expr->as.actor_send.message);
    break;
  case EXPR_ACTOR_REQUEST:
    freeExpr(expr->as.actor_request.receiver);
    freeExpr(expr->as.actor_request.message);
    break;
  }

  freeTypeInfoFields(&expr->inferredType);
  FREE(&vm, Expr, expr);
}

void freeStmt(Stmt *stmt) {
  if (!stmt)
    return;

  switch (stmt->type) {
  case STMT_TYPE_ALIAS:
    free(stmt->as.type_alias.name);
    freeTypeInfoFields(&stmt->as.type_alias.targetType);
    break;
  case STMT_TRAIT_DECL:
    free(stmt->as.trait_decl.name);
    freeStmtList(stmt->as.trait_decl.methods);
    break;
  case STMT_ACTOR_DECL:
    free(stmt->as.actor_decl.name);
    if(stmt->as.actor_decl.fields) freeStmtList(stmt->as.actor_decl.fields);
    if(stmt->as.actor_decl.receives) freeStmtList(stmt->as.actor_decl.receives);
    break;
  case STMT_RECEIVE:
    free(stmt->as.receive_stmt.messageType);
    if(stmt->as.receive_stmt.messageVar) free(stmt->as.receive_stmt.messageVar);
    if(stmt->as.receive_stmt.body) freeStmtList(stmt->as.receive_stmt.body);
    freeTypeInfoFields(&stmt->as.receive_stmt.returnType);
    break;
  case STMT_EXPRESSION:
    freeExpr(stmt->as.expression.expression);
    break;
  case STMT_VAR_DECL:
    free(stmt->as.var_decl.name);
    freeExpr(stmt->as.var_decl.initializer);
    freeTypeInfoFields(&stmt->as.var_decl.type);
    break;
  case STMT_FUNC_DECL:
    free(stmt->as.func_decl.name);
    if (stmt->as.func_decl.params) freeStringList(stmt->as.func_decl.params);
    if (stmt->as.func_decl.paramTypes) freeStringList(stmt->as.func_decl.paramTypes);
    if (stmt->as.func_decl.body) freeStmtList(stmt->as.func_decl.body);
    if (stmt->as.func_decl.contextCondition) freeExpr(stmt->as.func_decl.contextCondition);
    if (stmt->as.func_decl.genericParams) freeStringList(stmt->as.func_decl.genericParams);
    if (stmt->as.func_decl.genericBounds) freeStringList(stmt->as.func_decl.genericBounds);
    freeTypeInfoFields(&stmt->as.func_decl.returnType);
    break;
  case STMT_CLASS_DECL:
    free(stmt->as.class_decl.name);
    if (stmt->as.class_decl.superclass) freeExpr(stmt->as.class_decl.superclass);
    if (stmt->as.class_decl.interfaces) freeStringList(stmt->as.class_decl.interfaces);
    if (stmt->as.class_decl.methods) freeStmtList(stmt->as.class_decl.methods);
    if (stmt->as.class_decl.genericParams) freeStringList(stmt->as.class_decl.genericParams);
    if (stmt->as.class_decl.genericBounds) freeStringList(stmt->as.class_decl.genericBounds);
    break;
  case STMT_INTERFACE_DECL:
    free(stmt->as.interface_decl.name);
    freeStmtList(stmt->as.interface_decl.methods);
    break;
  case STMT_USE_DECL:
    freeStringList(stmt->as.use_decl.modules);
    break;
  case STMT_IF:
    freeExpr(stmt->as.if_stmt.condition);
    freeStmt(stmt->as.if_stmt.then_branch);
    freeStmt(stmt->as.if_stmt.else_branch);
    break;
  case STMT_WHILE:
    freeExpr(stmt->as.while_stmt.condition);
    freeStmt(stmt->as.while_stmt.body);
    break;
  case STMT_FOR:
    freeStmt(stmt->as.for_stmt.initializer);
    freeExpr(stmt->as.for_stmt.condition);
    freeExpr(stmt->as.for_stmt.increment);
    freeStmt(stmt->as.for_stmt.body);
    break;
  case STMT_RETURN:
    freeExpr(stmt->as.return_stmt.value);
    break;
  case STMT_BLOCK:
    freeStmtList(stmt->as.block.statements);
    break;
  case STMT_BREAK:
  case STMT_CONTINUE:
    // No fields to free
    break;
  case STMT_SWITCH:
    freeExpr(stmt->as.switch_stmt.value);
    freeSwitchCaseList(stmt->as.switch_stmt.cases);
    freeStmtList(stmt->as.switch_stmt.default_case);
    break;
  case STMT_TRY_CATCH:
    freeStmtList(stmt->as.try_catch.try_block);
    free(stmt->as.try_catch.catch_var);
    freeStmtList(stmt->as.try_catch.catch_block);
    freeStmtList(stmt->as.try_catch.finally_block);
    break;
  case STMT_THROW:
    freeExpr(stmt->as.throw_stmt.value);
    break;
  case STMT_PRINT:
    freeExpr(stmt->as.print.expression);
    break;
  case STMT_EXTERN_DECL:
    free(stmt->as.extern_decl.libraryPath);
    free(stmt->as.extern_decl.symbolName);
    free(stmt->as.extern_decl.name);
    freeStringList(stmt->as.extern_decl.params);
    break;
  case STMT_INTENT_DECL:
    free(stmt->as.intent_decl.name);
    freeStringList(stmt->as.intent_decl.params);
    freeStringList(stmt->as.intent_decl.paramTypes);
    freeTypeInfoFields(&stmt->as.intent_decl.returnType);
    break;
  case STMT_RESOLVER_DECL:
    free(stmt->as.resolver_decl.name);
    free(stmt->as.resolver_decl.targetIntent);
    freeStmtList(stmt->as.resolver_decl.body);
    freeExprList(stmt->as.resolver_decl.patterns);
    break;
  case STMT_RESILIENT:
    freeStmtList(stmt->as.resilient.body);
    if(stmt->as.resilient.strategy) free(stmt->as.resilient.strategy);
    if(stmt->as.resilient.recoveryBody) freeStmtList(stmt->as.resilient.recoveryBody);
    if(stmt->as.resilient.recovery_var) free(stmt->as.resilient.recovery_var);
    break;
  case STMT_POLICY_DECL:
    free(stmt->as.policy_decl.policyName);
    free(stmt->as.policy_decl.target);
    freeStmtList(stmt->as.policy_decl.rules);
    break;
  case STMT_NODE_DECL:
    free(stmt->as.node_decl.name);
    if(stmt->as.node_decl.capabilities) freeStringList(stmt->as.node_decl.capabilities);
    break;
  case STMT_DISTRIBUTED_DECL:
    free(stmt->as.distributed_decl.name);
    freeStmtList(stmt->as.distributed_decl.fields);
    break;
  case STMT_MODEL_DECL:
    free(stmt->as.model_decl.name);
    if(stmt->as.model_decl.architecture) free(stmt->as.model_decl.architecture);
    if(stmt->as.model_decl.body) freeStmtList(stmt->as.model_decl.body);
    break;
  case STMT_QUANTUM_BLOCK:
    if(stmt->as.quantum_block.body) freeStmtList(stmt->as.quantum_block.body);
    break;
  case STMT_GPU_BLOCK:
    if(stmt->as.gpu_block.kernelName) free(stmt->as.gpu_block.kernelName);
    if(stmt->as.gpu_block.body) freeStmtList(stmt->as.gpu_block.body);
    break;
  case STMT_VERIFY:
    free(stmt->as.verify_stmt.identityName);
    if(stmt->as.verify_stmt.body) freeStmtList(stmt->as.verify_stmt.body);
    break;
  case STMT_TENSOR_DECL:
    free(stmt->as.tensor_decl.name);
    free(stmt->as.tensor_decl.dataType);
    if (stmt->as.tensor_decl.dims) {
      FREE_ARRAY(&vm, int, stmt->as.tensor_decl.dims, stmt->as.tensor_decl.dimCount);
    }
    freeExpr(stmt->as.tensor_decl.initializer);
    break;
  case STMT_CONTEXT_DECL:
    free(stmt->as.context_decl.name);
    if(stmt->as.context_decl.layers) freeStmtList(stmt->as.context_decl.layers);
    break;
  case STMT_LAYER_DECL:
    free(stmt->as.layer_decl.name);
    if(stmt->as.layer_decl.methods) freeStmtList(stmt->as.layer_decl.methods);
    break;
  case STMT_ACTIVATE:
    freeExpr(stmt->as.activate_stmt.contextExpr);
    if(stmt->as.activate_stmt.body) freeStmtList(stmt->as.activate_stmt.body);
    break;
  case STMT_UI_APP:
    free(stmt->as.ui_app.name);
    freeStmtList(stmt->as.ui_app.body);
    break;
  case STMT_UI_WINDOW:
    free(stmt->as.ui_window.name);
    freeStmtList(stmt->as.ui_window.body);
    break;
  case STMT_UI_COMPONENT:
    free(stmt->as.ui_component.tag);
    freeDictPairList(stmt->as.ui_component.props);
    freeStmtList(stmt->as.ui_component.children);
    break;
  case STMT_UI_STATE:
    free(stmt->as.ui_state.name);
    freeExpr(stmt->as.ui_state.initializer);
    break;
  case STMT_UI_ACTION:
    free(stmt->as.ui_action.name);
    freeStmtList(stmt->as.ui_action.body);
    break;
  }

  FREE(&vm, Stmt, stmt);
}


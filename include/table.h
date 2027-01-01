// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#ifndef PROX_TABLE_H
#define PROX_TABLE_H

#include "common.h"
#include "value.h"

struct Entry {
  ObjString *key;
  Value value;
};

struct Table {
  int count;
  int capacity;
  Entry *entries;
  uint8_t *ctrl;
};

void initTable(Table *table);
void freeTable(Table *table);
bool tableGet(Table *table, ObjString *key, Value *value);
Entry* tableGetEntry(Table* table, ObjString* key);
bool tableSet(Table *table, ObjString *key, Value value);
bool tableDelete(Table *table, ObjString *key);
void tableAddAll(Table *from, Table *to);
ObjString *tableFindString(Table *table, const char *chars, int length, uint32_t hash);
void markTable(struct VM *pvm, Table *table);
void tableRemoveWhite(Table *table);

#endif // PROX_TABLE_H

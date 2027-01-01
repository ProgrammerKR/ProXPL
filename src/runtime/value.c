// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-16
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "memory.h"

// Value-array allocation is GC-accounted to the global VM (see gc.h).
extern VM vm;
#include "object.h"
#include "value.h"


void initValueArray(ValueArray *array) {
  array->values = NULL;
  array->capacity = 0;
  array->count = 0;
}

void writeValueArray(ValueArray *array, Value value) {
  if (array->capacity < array->count + 1) {
    int oldCapacity = array->capacity;
    array->capacity = GROW_CAPACITY(oldCapacity);
    array->values =
        GROW_ARRAY(&vm, Value, array->values, oldCapacity, array->capacity);
  }

  array->values[array->count] = value;
  array->count++;
}

void freeValueArray(ValueArray *array) {
  FREE_ARRAY(&vm, Value, array->values, array->capacity);
  initValueArray(array);
}

// ------------------------------------------------------------------
// Value rendering (shared by printValue and the to_string native).
// Containers render their contents recursively (see value.h).
// ------------------------------------------------------------------

typedef struct {
  char *data;
  size_t length;
  size_t capacity;
  int budget; /* scalar/container elements left to render */
} RenderBuffer;

static void renderReserve(RenderBuffer *rb, size_t extra) {
  if (rb->length + extra + 1 > rb->capacity) {
    size_t newCapacity = rb->capacity > 0 ? rb->capacity : 64;
    while (newCapacity < rb->length + extra + 1) newCapacity *= 2;
    rb->data = (char *)realloc(rb->data, newCapacity);
    rb->capacity = newCapacity;
  }
}

static void renderAppendN(RenderBuffer *rb, const char *s, size_t n) {
  renderReserve(rb, n);
  memcpy(rb->data + rb->length, s, n);
  rb->length += n;
  rb->data[rb->length] = '\0';
}

static void renderAppend(RenderBuffer *rb, const char *s) {
  renderAppendN(rb, s, strlen(s));
}

static void renderAppendChar(RenderBuffer *rb, char c) {
  renderAppendN(rb, &c, 1);
}

static void renderAppendQuoted(RenderBuffer *rb, const char *s) {
  renderAppendChar(rb, '"');
  for (const char *p = s; *p != '\0'; p++) {
    switch (*p) {
      case '"': renderAppend(rb, "\\\""); break;
      case '\\': renderAppend(rb, "\\\\"); break;
      case '\n': renderAppend(rb, "\\n"); break;
      case '\r': renderAppend(rb, "\\r"); break;
      case '\t': renderAppend(rb, "\\t"); break;
      default: renderAppendChar(rb, *p); break;
    }
  }
  renderAppendChar(rb, '"');
}

static void renderValue(RenderBuffer *rb, Value value, int depth);

static void renderTensor(RenderBuffer *rb, ObjTensor *tensor, int dim, int offset) {
  int d = tensor->dims[dim];
  if (d < 0) d = 0;
  renderAppendChar(rb, '[');
  int stride = 1;
  for (int i = dim + 1; i < tensor->dimCount; i++) {
    int step = tensor->dims[i];
    stride *= (step < 0 ? 0 : step);
  }
  for (int i = 0; i < d; i++) {
    if (i > 0) renderAppend(rb, ", ");
    if (rb->budget-- <= 0) { renderAppend(rb, "..."); break; }
    if (dim == tensor->dimCount - 1) {
      char num[64];
      snprintf(num, sizeof(num), "%g", tensor->data[offset + i]);
      renderAppend(rb, num);
    } else {
      renderTensor(rb, tensor, dim + 1, offset + i * stride);
    }
  }
  renderAppendChar(rb, ']');
}

static void renderValue(RenderBuffer *rb, Value value, int depth) {
  if (depth > 12 || rb->budget < 0) {
    renderAppend(rb, "...");
    return;
  }
  if (IS_BOOL(value)) { renderAppend(rb, AS_BOOL(value) ? "true" : "false"); return; }
  if (IS_NULL(value)) { renderAppend(rb, "null"); return; }
  if (IS_NUMBER(value)) {
    char num[64];
    snprintf(num, sizeof(num), "%g", AS_NUMBER(value));
    renderAppend(rb, num);
    return;
  }
  if (!IS_OBJ(value)) { renderAppend(rb, "<object>"); return; }

  switch (OBJ_TYPE(value)) {
    case OBJ_STRING:
      if (depth == 0) renderAppend(rb, AS_CSTRING(value));
      else renderAppendQuoted(rb, AS_CSTRING(value));
      break;
    case OBJ_LIST: {
      struct ObjList *list = AS_LIST(value);
      renderAppendChar(rb, '[');
      for (int i = 0; i < list->count; i++) {
        if (i > 0) renderAppend(rb, ", ");
        if (rb->budget-- <= 0) { renderAppend(rb, "..."); break; }
        renderValue(rb, list->items[i], depth + 1);
      }
      renderAppendChar(rb, ']');
      break;
    }
    case OBJ_DICTIONARY: {
      struct ObjDictionary *dict = AS_DICTIONARY(value);
      Table *table = &dict->items;
      renderAppendChar(rb, '{');
      int shown = 0;
      if (table->entries != NULL) {
        for (int i = 0; i < table->capacity; i++) {
          Entry *entry = &table->entries[i];
          if (entry->key == NULL) continue;
          if (shown++ > 0) renderAppend(rb, ", ");
          if (rb->budget-- <= 0) { renderAppend(rb, "..."); break; }
          renderAppendQuoted(rb, entry->key->chars);
          renderAppend(rb, ": ");
          renderValue(rb, entry->value, depth + 1);
        }
      }
      renderAppendChar(rb, '}');
      break;
    }
    case OBJ_TENSOR: {
      ObjTensor *tensor = AS_TENSOR(value);
      if (tensor->dimCount <= 0 || tensor->dims == NULL || tensor->data == NULL) {
        renderAppend(rb, "[]");
      } else {
        renderTensor(rb, tensor, 0, 0);
      }
      break;
    }
    case OBJ_FUNCTION: {
      ObjFunction *fn = (ObjFunction *)AS_OBJ(value);
      if (fn->name == NULL) {
        renderAppend(rb, "<script>");
      } else {
        renderAppend(rb, "<fn ");
        renderAppend(rb, fn->name->chars);
        renderAppendChar(rb, '>');
      }
      break;
    }
    case OBJ_CLOSURE: {
      ObjClosure *cl = (ObjClosure *)AS_OBJ(value);
      if (cl->function != NULL) renderValue(rb, OBJ_VAL(cl->function), depth + 1);
      else renderAppend(rb, "<closure>");
      break;
    }
    case OBJ_CLASS: {
      struct ObjClass *klass = (struct ObjClass *)AS_OBJ(value);
      renderAppend(rb, "<class ");
      renderAppend(rb, klass->name ? klass->name->chars : "anonymous");
      renderAppendChar(rb, '>');
      break;
    }
    case OBJ_INSTANCE: {
      struct ObjInstance *inst = (struct ObjInstance *)AS_OBJ(value);
      renderAppend(rb, "<instance ");
      renderAppend(rb, (inst->klass && inst->klass->name) ? inst->klass->name->chars : "anonymous");
      renderAppendChar(rb, '>');
      break;
    }
    case OBJ_MODULE: {
      ObjModule *mod = (ObjModule *)AS_OBJ(value);
      renderAppend(rb, "<module ");
      renderAppend(rb, mod->name ? mod->name->chars : "unknown");
      renderAppendChar(rb, '>');
      break;
    }
    case OBJ_NATIVE:
      renderAppend(rb, "<native fn>");
      break;
    case OBJ_BOUND_METHOD: {
      struct ObjBoundMethod *bm = (struct ObjBoundMethod *)AS_OBJ(value);
      if (bm->method && bm->method->function) {
        renderValue(rb, OBJ_VAL(bm->method->function), depth + 1);
      } else {
        renderAppend(rb, "<bound method>");
      }
      break;
    }
    case OBJ_FOREIGN: {
      ObjForeign *f = (ObjForeign *)AS_OBJ(value);
      renderAppend(rb, "<foreign fn ");
      renderAppend(rb, f->name ? f->name : "unknown");
      renderAppendChar(rb, '>');
      break;
    }
    default:
      renderAppend(rb, "<object>");
      break;
  }
}

char *valueToCString(Value value) {
  RenderBuffer rb;
  rb.data = NULL;
  rb.length = 0;
  rb.capacity = 0;
  rb.budget = 1000;
  renderValue(&rb, value, 0);
  if (rb.data == NULL) {
    rb.data = (char *)malloc(1);
    rb.data[0] = '\0';
  }
  return rb.data;
}

void printValue(Value value) {
  if (IS_BOOL(value)) {
    printf(AS_BOOL(value) ? "true" : "false");
  } else if (IS_NULL(value)) {
    printf("null");
  } else if (IS_NUMBER(value)) {
    printf("%g", AS_NUMBER(value));
  } else if (IS_OBJ(value)) {
    switch (OBJ_TYPE(value)) {
      case OBJ_LIST:
      case OBJ_DICTIONARY:
      case OBJ_TENSOR: {
        char *rendered = valueToCString(value);
        fputs(rendered, stdout);
        free(rendered);
        break;
      }
      default:
        printObject(value);
        break;
    }
  }
}

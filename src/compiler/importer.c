// --------------------------------------------------
//   Project: ProX Programming Language (ProXPL)
//   Author:  ProgrammerKR
//   Created: 2025-12-22
//   Copyright © 2025. ProXentix India Pvt. Ltd.  All rights reserved.
// --------------------------------------------------

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../include/common.h"
#include "../../include/importer.h"
#include "../../include/memory.h"
#include "../../include/object.h"
#include "../../include/vm.h"

// Access VM for string interning and memory
extern VM vm;

void initImporter(Importer *importer) {
  importer->searchPaths = NULL;
  importer->pathCount = 0;
  initTable(&importer->modules);
  
  // Add default search path "."
  addSearchPath(importer, ".");
}

bool addSearchPath(Importer *importer, const char *path) {
    if (!importer || !path) return false;
    size_t len = strlen(path);
    char* pathCopy = (char*)malloc(len + 1);
    if (!pathCopy) return false;
    memcpy(pathCopy, path, len + 1);

    char** newPaths = (char**)realloc(importer->searchPaths, sizeof(char*) * (size_t)(importer->pathCount + 1));
    if (!newPaths) {
        free(pathCopy);
        return false;
    }
    importer->searchPaths = newPaths;
    importer->searchPaths[importer->pathCount++] = pathCopy;
    return true;
}

bool loadModule(Importer *importer, const char *moduleName, void** result) {
    if (!importer || !moduleName || !result) return false;

    // 1. Strings must be interned for table lookups
    ObjString* nameObj = copyString(moduleName, (int)strlen(moduleName));
    push(&vm, OBJ_VAL(nameObj)); // GC Protection

    // 2. Check Cache
    Value cached;
    if (tableGet(&importer->modules, nameObj, &cached)) {
        if (IS_MODULE(cached)) {
            *result = AS_MODULE(cached);
            pop(&vm); // nameObj
            return true;
        }
    }

    // 3. Check for .prox file in search paths
    size_t modLen = strlen(moduleName);
    char* relPath = (char*)malloc(modLen + 6); // ".prox" + NUL
    if (!relPath) {
        pop(&vm);
        return false;
    }
    memcpy(relPath, moduleName, modLen);
    for (size_t i = 0; i < modLen; i++) {
        if (relPath[i] == '.') relPath[i] = '/';
    }
    memcpy(relPath + modLen, ".prox", 6);

    for (int i = 0; i < importer->pathCount; i++) {
        const char* base = importer->searchPaths[i];
        size_t need = strlen(base) + 1 + modLen + 6;
        char* pathBuf = (char*)malloc(need);
        if (!pathBuf) continue;
        snprintf(pathBuf, need, "%s/%s", base, relPath);
        FILE* file = fopen(pathBuf, "r");
        if (file) {
            fclose(file);
            ObjString* pathStr = copyString(pathBuf, (int)strlen(pathBuf));
            push(&vm, OBJ_VAL(pathStr));
            tableSet(&importer->modules, nameObj, OBJ_VAL(pathStr));
            pop(&vm); // pathStr
            *result = pathStr;
            free(pathBuf);
            free(relPath);
            pop(&vm); // nameObj
            return true;
        }
        free(pathBuf);
    }
    free(relPath);

    // 4. Module not in cache or disk - try to create it as a native module
    ObjModule* mod = newModule(nameObj);
    if (mod != NULL) {
        push(&vm, OBJ_VAL(mod));
        tableSet(&importer->modules, nameObj, OBJ_VAL(mod));
        pop(&vm); // mod
        *result = mod;
        pop(&vm); // nameObj
        return true;
    }

    pop(&vm); // nameObj
    return false;
}

void freeImporter(Importer *importer) {
    if (!importer) return;
    for (int i = 0; i < importer->pathCount; i++) {
        free(importer->searchPaths[i]);
    }
    free(importer->searchPaths);
    importer->searchPaths = NULL;
    importer->pathCount = 0;
    freeTable(&importer->modules);
}

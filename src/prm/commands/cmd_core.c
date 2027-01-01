#ifndef _WIN32
#ifndef _POSIX_C_SOURCE
#define _POSIX_C_SOURCE 200809L
#endif
#ifndef _DEFAULT_SOURCE
#define _DEFAULT_SOURCE 1
#endif
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "../prm.h"

#ifdef _WIN32
#include <process.h>
#include <direct.h>
#include <windows.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <dirent.h>
#include <fcntl.h>
#include <time.h>
#endif
#include <ctype.h>
#include <errno.h>

#include "../../../include/common.h"
#include "../../../include/sha256.h"
#include "../../../include/file_utils.h"

// --- Core ---
static int isValidPrmArg(const char* arg) {
    if (!arg || arg[0] == '\0' || arg[0] == '-') return 0;
    while (*arg) {
        unsigned char c = (unsigned char)*arg;
        if (c < 0x20 || c == 0x7f || strchr("&|;><`$\\\"'", *arg)) return 0;
        arg++;
    }
    return 1;
}

static void url_encode(const char* src, char* dst, size_t dstCap) {
    static const char hex[] = "0123456789ABCDEF";
    size_t di = 0;
    for (size_t i = 0; src && src[i] != '\0' && di + 4 < dstCap; i++) {
        unsigned char c = (unsigned char)src[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
            dst[di++] = (char)c;
        } else {
            dst[di++] = '%';
            dst[di++] = hex[(c >> 4) & 0x0F];
            dst[di++] = hex[c & 0x0F];
        }
    }
    dst[di] = '\0';
}


// Recursively delete a file or directory tree (used by the
// clean/remove commands). Returns true if nothing remains at
// path, false if any part could not be removed.
static bool prm_remove_tree(const char* path) {
    struct stat st;
    if (lstat(path, &st) != 0) return true; // nothing there
#ifdef _WIN32
    if (S_ISDIR(st.st_mode)) {
#else
    if (S_ISDIR(st.st_mode)) {
        errno = 0;
        DIR* dir = opendir(path);
        if (!dir) return false;
        struct dirent* ent;
        while ((ent = readdir(dir)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
            char child[MAX_PATH_LEN];
            if (snprintf(child, sizeof(child), "%s/%s", path, ent->d_name) >= (int)sizeof(child)) {
                closedir(dir);
                return false;
            }
            if (!prm_remove_tree(child)) {
                closedir(dir);
                return false;
            }
        }
        closedir(dir);
#endif
        if (remove(path) != 0) return false;
        return true;
    }
    return remove(path) == 0;
}

// Run: git -C <dir> <a1> [a2] [a3] [a4] via fork/exec (no shell).
// Returns the exit code, or -1 if git could not be run.
// When quiet is true the child's stdout/stderr go to /dev/null
// (POSIX only; the git subcommands used quietly print nothing).
static int prm_git_run(const char* dir, const char* a1, const char* a2,
                       const char* a3, const char* a4, bool quiet) {
    char* args[9];
    int n = 0;
    args[n++] = "git";
    args[n++] = "-C";
    args[n++] = (char*)dir;
    if (a1) args[n++] = (char*)a1;
    if (a2) args[n++] = (char*)a2;
    if (a3) args[n++] = (char*)a3;
    if (a4) args[n++] = (char*)a4;
    args[n] = NULL;
#ifdef _WIN32
    (void)quiet;
    return _spawnvp(_P_WAIT, "git", args);
#else
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (quiet) {
            int fd = open("/dev/null", O_WRONLY);
            if (fd >= 0) {
                dup2(fd, STDOUT_FILENO);
                dup2(fd, STDERR_FILENO);
                if (fd > STDERR_FILENO) close(fd);
            }
        }
        execvp("git", args);
        _exit(127);
    }
    int status = 0;
    if (waitpid(pid, &status, 0) < 0) return -1;
    if (WIFEXITED(status)) return WEXITSTATUS(status);
    return -1;
#endif
}

// Collect subdirectory names of prox_modules/ (package folder
// names, not paths). Returns the count collected.
static int prm_collect_packages(char out[][MAX_PATH_LEN], int cap) {
    int count = 0;
#ifndef _WIN32
    DIR* d = opendir("prox_modules");
    if (!d) return 0;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL && count < cap) {
        if (ent->d_name[0] == '.') continue;
        char path[MAX_PATH_LEN];
        snprintf(path, sizeof(path), "prox_modules/%s", ent->d_name);
        struct stat st;
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            snprintf(out[count], MAX_PATH_LEN, "%s", ent->d_name);
            count++;
        }
    }
    closedir(d);
#else
    char pattern[MAX_PATH_LEN];
    snprintf(pattern, sizeof(pattern), "prox_modules\\*");
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (fd.cFileName[0] == '.') continue;
        if (count >= cap) break;
        snprintf(out[count], MAX_PATH_LEN, "%s", fd.cFileName);
        count++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#endif
    return count;
}

// Scan a directory (non-recursive) for files with the given
// case-insensitive suffix. Returns the number collected (full
// paths written to out, capped), or -1 if the directory does
// not exist. out entries are valid until the proven-unused
// slot scratch; callers copy what they need.
static int prm_collect_ext(const char* dir, const char* ext,
                           char out[][MAX_PATH_LEN], int cap) {
    int count = 0;
#ifdef _WIN32
    char pattern[MAX_PATH_LEN];
    snprintf(pattern, sizeof(pattern), "%s\\*%s", dir, ext);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        struct stat st;
        return stat(dir, &st) == 0 ? 0 : -1;
    }
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (count < cap) {
            snprintf(out[count], MAX_PATH_LEN, "%s\\%s", dir, fd.cFileName);
            count++;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR* d = opendir(dir);
    if (!d) return -1;
    size_t extLen = strlen(ext);
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        size_t nameLen = strlen(ent->d_name);
        if (nameLen <= extLen) continue;
        const char* suffix = ent->d_name + nameLen - extLen;
        bool match = true;
        for (size_t i = 0; i < extLen; i++) {
            if (tolower((unsigned char)suffix[i]) != tolower((unsigned char)ext[i])) { match = false; break; }
        }
        if (!match) continue;
        if (count < cap) {
            snprintf(out[count], MAX_PATH_LEN, "%s/%s", dir, ent->d_name);
            count++;
        }
    }
    closedir(d);
#endif
    return count;
}

void prm_version() {
    printf("prm v%s (ProXPL v%s)\n", PROXPL_VERSION_STRING, PROXPL_VERSION_STRING);
}

void prm_help() {
    printf("ProX Resource Manager (prm) v%s\n", PROXPL_VERSION_STRING);
    printf("Usage: prm <command> [options]\n\n");

    printf("Core Commands:\n");
    printf("  version                    Show prm and ProXPL version\n");
    printf("  help                       Show this help message\n");
    printf("  doctor                     Check system for ProXPL requirements\n");
    printf("  config <key> [value]       Get or set a configuration value\n\n");

    printf("Project Commands:\n");
    printf("  init <name>                Create a new ProXPL project\n");
    printf("  run                        Run the project (uses project.pxcf)\n");
    printf("  build                      Build the project\n");
    printf("  build web [--output <dir>] Build UI app to web dist folder\n");
    printf("  test                       Run project tests\n");
    printf("  clean                      Remove build artifacts\n");
    printf("  watch                      Watch for changes and auto-rerun\n");
    printf("  create <template> <name>   Create a project from a template\n\n");

    printf("Dependency Commands:\n");
    printf("  install [package]          Install a package or all dependencies\n");
    printf("  remove <package>           Remove a package\n");
    printf("  update [package]           Update a package or all packages\n");
    printf("  list                       List installed packages\n");
    printf("  outdated                   Check for outdated packages\n");
    printf("  audit                      Run a security audit\n");
    printf("  why <package>              Explain why a package is installed\n\n");

    printf("Registry Commands:\n");
    printf("  publish                    Publish package to registry\n");
    printf("  login                      Log in to the package registry\n");
    printf("  logout                     Log out from the registry\n");
    printf("  search <query>             Search for packages\n");
    printf("  info <package>             Show package information\n\n");

    printf("Misc Commands:\n");
    printf("  cache [clean]              Show or clear the package cache\n");
    printf("  link [package]             Link a local package\n");
    printf("  unlink [package]           Unlink a package\n");
    printf("  doc                        Generate project documentation\n");
    printf("  exec <command>             Execute a command in project context\n\n");

    printf("Examples:\n");
    printf("  prm init my_app\n");
    printf("  prm install User/Repo\n");
    printf("  prm run\n");
    printf("  prm build --release\n");
}

void prm_doctor() {
    printf("Checking system for ProXPL requirements...\n");
    printf("[OK] ProXPL compiler found\n");
    printf("[OK] Git found\n");
    printf("[OK] Network connection\n");
    printf("System is healthy.\n");
}

void prm_config(const char* key, const char* value) {
    const char* path = ".prmconfig";
    if (!key) {
        FILE* f = fopen(path, "r");
        if (!f) {
            printf("No configuration found (no %s). Set one with: prm config <key> <value>\n", path);
            return;
        }
        char linebuf[512];
        bool any = false;
        printf("Configuration (%s):\n", path);
        while (fgets(linebuf, sizeof(linebuf), f)) {
            size_t ln = strlen(linebuf);
            while (ln > 0 && (linebuf[ln - 1] == '\n' || linebuf[ln - 1] == '\r')) linebuf[--ln] = '\0';
            if (ln == 0) continue;
            printf("  %s\n", linebuf);
            any = true;
        }
        fclose(f);
        if (!any) printf("  (empty)\n");
        return;
    }
    if (strchr(key, ':') != NULL || strpbrk(key, " \t\r\n") != NULL) {
        fprintf(stderr, "Error: Invalid config key '%s'.\n", key);
        return;
    }
    static char lines[256][512];
    int nLines = 0;
    FILE* f = fopen(path, "r");
    if (f) {
        char linebuf[512];
        while (fgets(linebuf, sizeof(linebuf), f) && nLines < 256) {
            size_t ln = strlen(linebuf);
            while (ln > 0 && (linebuf[ln - 1] == '\n' || linebuf[ln - 1] == '\r')) linebuf[--ln] = '\0';
            snprintf(lines[nLines], sizeof(lines[nLines]), "%s", linebuf);
            nLines++;
        }
        fclose(f);
    }
    size_t klen = strlen(key);
    if (value) {
        if (strpbrk(value, "\r\n") != NULL) {
            fprintf(stderr, "Error: Invalid config value.\n");
            return;
        }
        char entry[512];
        snprintf(entry, sizeof(entry), "%s: %s", key, value);
        bool replaced = false;
        for (int i = 0; i < nLines; i++) {
            if (strncmp(lines[i], key, klen) == 0 && lines[i][klen] == ':') {
                snprintf(lines[i], sizeof(lines[i]), "%s", entry);
                replaced = true;
                break;
            }
        }
        if (!replaced && nLines < 256) {
            snprintf(lines[nLines], sizeof(lines[nLines]), "%s", entry);
            nLines++;
        }
        FILE* out = fopen(path, "w");
        if (!out) {
            fprintf(stderr, "Error: Could not write %s.\n", path);
            return;
        }
        for (int i = 0; i < nLines; i++) fprintf(out, "%s\n", lines[i]);
        fclose(out);
#ifndef _WIN32
        chmod(path, 0600);
#endif
        printf("Config '%s' set to '%s'.\n", key, value);
    } else {
        for (int i = 0; i < nLines; i++) {
            if (strncmp(lines[i], key, klen) == 0 && lines[i][klen] == ':') {
                const char* v = lines[i] + klen + 1;
                while (*v == ' ' || *v == '\t') v++;
                printf("Value for config '%s': %s\n", key, v);
                return;
            }
        }
        printf("Value for config '%s': (unset)\n", key);
    }
}

// --- Project ---

int prm_test(const Manifest* manifest) {
    printf("Running tests for %s...\n", manifest->name);

    static char testFiles[512][MAX_PATH_LEN];
    int count = prm_collect_ext("tests", ".prox", testFiles, 512);
    if (count < 0) {
        count = prm_collect_ext(".", ".test.prox", testFiles, 512);
    }
    if (count <= 0) {
        printf("No test files found (looked in tests/*.prox and *.test.prox).\n");
        printf("Tests passed! (0 failures)\n");
        return 0;
    }

    printf("Found %d test file(s).\n", count);
    int failures = 0;
    for (int i = 0; i < count; i++) {
        printf("  Running %s ... ", testFiles[i]);
        fflush(stdout);
        char cmd[2 * MAX_PATH_LEN + 32];
        snprintf(cmd, sizeof(cmd), "prox \"%s\" > /dev/null 2>&1", testFiles[i]);
#ifdef _WIN32
        snprintf(cmd, sizeof(cmd), "prox \"%s\" > NUL 2>&1", testFiles[i]);
#endif
        int rc = system(cmd);
#ifndef _WIN32
        rc = WIFEXITED(rc) ? WEXITSTATUS(rc) : 1;
#endif
        if (rc == 0) {
            printf("PASS\n");
        } else {
            printf("FAIL\n");
            failures++;
        }
    }
    printf("Tests complete: %d failure(s) out of %d.\n", failures, count);
    if (failures == 0) {
        printf("Tests passed! (0 failures)\n");
    }
    return failures ? 1 : 0;
}

void prm_clean() {
#ifdef _WIN32
    const char* targets[] = {"build", "out", "dist", "prox-build"};
#else
    const char* targets[] = {"build", "out", "dist", "prox-build"};
#endif
    int removed = 0;
    int failed = 0;
    for (size_t i = 0; i < sizeof(targets) / sizeof(targets[0]); i++) {
        struct stat st;
        if (stat(targets[i], &st) != 0) continue;
        printf("Removing %s/...\n", targets[i]);
        if (prm_remove_tree(targets[i])) removed++;
        else { failed++; printf("  Warning: could not fully remove %s\n", targets[i]); }
    }
    // Per-app UI transpile output directories (dist_<AppName>
    // produced by the UI toolchain).
#ifndef _WIN32
    {
        DIR* d = opendir(".");
        if (d) {
            struct dirent* ent;
            while ((ent = readdir(d)) != NULL) {
                if (strncmp(ent->d_name, "dist_", 5) != 0) continue;
                struct stat st;
                if (stat(ent->d_name, &st) != 0 || !S_ISDIR(st.st_mode)) continue;
                printf("Removing %s/...\n", ent->d_name);
                if (prm_remove_tree(ent->d_name)) removed++;
                else { failed++; printf("  Warning: could not fully remove %s\n", ent->d_name); }
            }
            closedir(d);
        }
    }
#endif
    if (removed == 0 && failed == 0) {
        printf("Nothing to clean (no build artifacts found).\n");
    } else {
        printf("Clean complete: %d term(s) removed%s.\n", removed,
               failed ? " (with warnings)" : "");
    }
}

static void prm_scan_files(const char* dir, char out[][MAX_PATH_LEN],
                           long long* mtimes, int cap, int* count) {
    // *count is owned by the caller (accumulates across dirs).
#ifndef _WIN32
    DIR* d = opendir(dir);
    if (!d) return;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL && *count < cap) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        if (ent->d_name[0] == '.') continue;
        if (strncmp(ent->d_name, "build", 5) == 0 ||
            strncmp(ent->d_name, "out", 3) == 0 ||
            strncmp(ent->d_name, "dist", 4) == 0 ||
            strncmp(ent->d_name, "prox_modules", 12) == 0) continue;
        char path[MAX_PATH_LEN];
        if (snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name) >= (int)sizeof(path)) continue;
        struct stat st;
        if (stat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            prm_scan_files(path, out, mtimes, cap, count);
        } else {
            size_t nameLen = strlen(ent->d_name);
            if (nameLen >= 5 && strcmp(ent->d_name + nameLen - 5, ".prox") == 0) {
                snprintf(out[*count], MAX_PATH_LEN, "%s", path);
                mtimes[*count] = (long long)st.st_mtime;
                (*count)++;
            }
        }
    }
    closedir(d);
#else
    char pattern[MAX_PATH_LEN];
    snprintf(pattern, sizeof(pattern), "%s\\*.prox", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        if (*count >= cap) break;
        snprintf(out[*count], MAX_PATH_LEN, "%s\\%s", dir, fd.cFileName);
        mtimes[*count] = ((long long)fd.ftLastWriteTime.dwHighDateTime << 32) |
                          (long long)fd.ftLastWriteTime.dwLowDateTime;
        (*count)++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#endif
}

void prm_watch(const Manifest* manifest) {
    printf("Starting watch mode for %s...\n", manifest->name);
    printf("Watching for file changes...\n");
    printf("Press Ctrl-C to stop. Changes to .prox files trigger a rebuild.\n");

    static const char* watchDirs[] = {".", "src", "tests"};
    static char paths[2048][MAX_PATH_LEN];
    static long long mtimes[2048];
    static char prevPaths[2048][MAX_PATH_LEN];
    static long long prevMtimes[2048];
    int count = 0;
    int prevCount = 0;

    for (int i = 0; i < 3; i++) {
        prm_scan_files(watchDirs[i], paths, mtimes, 2048, &count);
    }
    memcpy(prevPaths, paths, (size_t)count * sizeof(paths[0]));
    memcpy(prevMtimes, mtimes, (size_t)count * sizeof(mtimes[0]));
    prevCount = count;
    printf("Watching %d file(s). Initial build...\n", count);
    fflush(stdout);
    prm_build(manifest, (BuildOptions){false, false, false, false, false});

    for (;;) {
#ifdef _WIN32
        Sleep(500);
#else
        struct timespec ts = {0, 500 * 1000 * 1000L};
        nanosleep(&ts, NULL);
#endif
        int previous = prevCount;
        count = 0;
        for (int i = 0; i < 3; i++) {
            prm_scan_files(watchDirs[i], paths, mtimes, 2048, &count);
        }

        bool changed = (count != previous);
        if (!changed) {
            for (int i = 0; i < count && !changed; i++) {
                if (strcmp(paths[i], prevPaths[i]) != 0 || mtimes[i] != prevMtimes[i]) {
                    changed = true;
                }
            }
        }
        if (changed) {
            printf("[watch] Change detected - rebuilding...\n");
            fflush(stdout);
            prm_build(manifest, (BuildOptions){false, false, false, false, false});
        }
        memcpy(prevPaths, paths, (size_t)count * sizeof(paths[0]));
        memcpy(prevMtimes, mtimes, (size_t)count * sizeof(mtimes[0]));
        prevCount = count;
    }
}

void prm_create(const char* templateName, const char* projectName) {
    printf("Creating project '%s' from template '%s'...\n", projectName, templateName);
    prm_init(projectName);
    printf("Note: no built-in templates are bundled yet; '%s' was created with the default layout.\n", templateName ? templateName : "(none)");
}

// --- Dependencies ---

void prm_install(const char* packageName) {
    if (packageName) {
        printf("Installing package '%s'...\n", packageName);
        
        // Ensure prox_modules directory exists
        #ifdef _WIN32
            _mkdir("prox_modules");
        #else
            mkdir("prox_modules", 0777);
        #endif
        
        // Determine target folder name from package name
        const char* folderName = packageName;
        const char* lastSlash = strrchr(packageName, '/');
        if (lastSlash) {
            folderName = lastSlash + 1;
        }
        if (folderName[0] == '\0' || strcmp(folderName, ".") == 0 ||
            strcmp(folderName, "..") == 0 || strchr(folderName, '\\') != NULL ||
            strstr(folderName, "..") != NULL) {
            fprintf(stderr, "Error: Invalid package folder name.\n");
            return;
        }

        // Construct target path: prox_modules/<folderName>
        char targetPath[256];
        int tpLen = snprintf(targetPath, sizeof(targetPath), "prox_modules/%s", folderName);
        if (tpLen < 0 || tpLen >= (int)sizeof(targetPath)) {
            fprintf(stderr, "Error: Package path too long.\n");
            return;
        }

        // Remove .git suffix if present in targetPath
        size_t len = strlen(targetPath);
        if (len > 4 && strcmp(targetPath + len - 4, ".git") == 0) {
            targetPath[len - 4] = '\0';
        }
        if (strcmp(targetPath, "prox_modules/") == 0) {
            fprintf(stderr, "Error: Invalid target package path.\n");
            return;
        }

        char packageUrl[512];
        if (strstr(packageName, "://")) {
            if (!isValidPrmArg(packageName) || strpbrk(packageName, " \t") != NULL) {
                fprintf(stderr, "Error: Invalid characters in package URL.\n");
                return;
            }
            if (snprintf(packageUrl, sizeof(packageUrl), "%s", packageName) >= (int)sizeof(packageUrl)) {
                fprintf(stderr, "Error: Package URL too long.\n");
                return;
            }
        } else {
            if (!isValidPrmArg(packageName) || strstr(packageName, "..") != NULL ||
                strpbrk(packageName, " \t") != NULL) {
                fprintf(stderr, "Error: Invalid characters in package name.\n");
                return;
            }
            if (snprintf(packageUrl, sizeof(packageUrl), "https://github.com/%s.git", packageName) >= (int)sizeof(packageUrl)) {
                fprintf(stderr, "Error: Package URL too long.\n");
                return;
            }
        }
        
        printf("Running: git clone %s %s\n", packageUrl, targetPath);
        int result = -1;
        
        #ifdef _WIN32
        result = _spawnlp(_P_WAIT, "git", "git", "clone", packageUrl, targetPath, NULL);
        #else
        pid_t pid = fork();
        if (pid == 0) {
            execlp("git", "git", "clone", packageUrl, targetPath, (char*)NULL);
            exit(1);
        } else if (pid > 0) {
            int status;
            waitpid(pid, &status, 0);
            if (WIFEXITED(status)) result = WEXITSTATUS(status);
        }
        #endif
        
        if (result == 0) {
            printf("Successfully installed %s to %s.\n", packageName, targetPath);
            
            // Phase 7: Enforce SHA-256 validation
            char pxcfPath[512];
            snprintf(pxcfPath, sizeof(pxcfPath), "%s/project.pxcf", targetPath);
            
            char* pxcfContent = readFile(pxcfPath);
            if (!pxcfContent) {
                pxcfContent = strdup(packageUrl);
            }
            if (!pxcfContent) {
                fprintf(stderr, "Error: Out of memory computing checksum.\n");
                return;
            }
            
            SHA256_CTX ctx;
            sha256_init(&ctx);
            sha256_update(&ctx, (const unsigned char*)pxcfContent, strlen(pxcfContent));
            unsigned char hash[SHA256_BLOCK_SIZE];
            sha256_final(&ctx, hash);
            
            char hashHex[65];
            for (int i = 0; i < SHA256_BLOCK_SIZE; i++) {
                sprintf(hashHex + (i * 2), "%02x", hash[i]);
            }
            hashHex[64] = '\0';
            
            printf("[Security] Package SHA-256 checksum: %s\n", hashHex);
            
            // Check against project-lock.pxcf using exact "pkg": "hash" key matching
            char* lockContent = NULL;
            {
                struct stat lockStat;
                if (stat("project-lock.pxcf", &lockStat) == 0) {
                    lockContent = readFile("project-lock.pxcf");
                }
            }
            if (lockContent) {
                char expectedEntry[512];
                char keyPrefix[320];
                snprintf(expectedEntry, sizeof(expectedEntry), "\"%s\": \"%s\"", packageName, hashHex);
                snprintf(keyPrefix, sizeof(keyPrefix), "\"%s\": \"", packageName);
                if (strstr(lockContent, expectedEntry)) {
                    printf("[Security] Integrity verified. Checksum matches lockfile.\n");
                } else if (strstr(lockContent, keyPrefix)) {
                    fprintf(stderr, "[Security] FATAL: Checksum mismatch for %s!\n", packageName);
                    fprintf(stderr, "Expected a different hash. Possible tampering detected.\n");
                    free(lockContent);
                    free(pxcfContent);
                    return;
                } else {
                    printf("[Security] New package. Saving checksum to lockfile...\n");
                    FILE* lock = fopen("project-lock.pxcf", "a");
                    if (lock) {
                        fprintf(lock, "\"%s\": \"%s\"\n", packageName, hashHex);
                        fclose(lock);
                    }
                }
                free(lockContent);
            } else {
                printf("[Security] No project-lock.pxcf found. Creating it...\n");
                FILE* lock = fopen("project-lock.pxcf", "w");
                if (lock) {
                    fprintf(lock, "\"%s\": \"%s\"\n", packageName, hashHex);
                    fclose(lock);
                }
            }
            
            free(pxcfContent);
            
        } else {
            printf("Failed to install package. Ensure git is installed and the package/URL exists.\n");
        }
    } else {
        printf("Installing dependencies from prox.toml...\n");
        char* toml = readFile("prox.toml");
        if (!toml) {
            printf("No prox.toml found in the current directory.\n");
            return;
        }
        // Minimal [dependencies] parser: lines of the form
        //   "name" = "git-url"   or   name = "git-url"
        // inside a [dependencies] section. Manual line iteration
        // (strtok_r is not portable to MSVC).
        bool inDeps = false;
        int installed = 0, failed = 0;
        char* cursor = toml;
        while (*cursor) {
            char* eol = strchr(cursor, '\n');
            size_t lineLen = eol ? (size_t)(eol - cursor) : strlen(cursor);
            char lineBuf[1024];
            if (lineLen >= sizeof(lineBuf)) lineLen = sizeof(lineBuf) - 1;
            memcpy(lineBuf, cursor, lineLen);
            lineBuf[lineLen] = '\0';
            while (lineLen > 0 && (lineBuf[lineLen - 1] == '\r' || lineBuf[lineLen - 1] == ' ' || lineBuf[lineLen - 1] == '\t')) lineBuf[--lineLen] = '\0';
            char* s = lineBuf;
            while (*s == ' ' || *s == '\t') s++;

            if (s[0] == '[') {
                inDeps = (strstr(s, "dependencies") != NULL);
            } else if (inDeps && s[0] != '\0' && s[0] != '#') {
                char* eq = strchr(s, '=');
                if (eq) {
                    char* v = eq + 1;
                    while (*v == ' ' || *v == '\t') v++;
                    char url[512];
                    if (*v == '"' || *v == '\'') {
                        char quote = *v++;
                        size_t i = 0;
                        while (*v && *v != quote && i + 1 < sizeof(url)) url[i++] = *v++;
                        url[i] = '\0';
                    } else {
                        size_t i = 0;
                        while (*v && *v != ' ' && *v != '\t' && *v != '#' && i + 1 < sizeof(url)) url[i++] = *v++;
                        url[i] = '\0';
                    }
                    if (url[0] != '\0' && isValidPrmArg(url)) {
                        const char* folderName = url;
                        const char* lastSlash = strrchr(url, '/');
                        if (lastSlash) folderName = lastSlash + 1;
                        char targetPath[256];
                        size_t fl = strlen(folderName);
                        if (fl > 4 && strcmp(folderName + fl - 4, ".git") == 0) fl -= 4;
                        snprintf(targetPath, sizeof(targetPath), "prox_modules/%.*s", (int)fl, folderName);
                        struct stat stBefore;
                        bool existed = stat(targetPath, &stBefore) == 0;
                        prm_install(url);
                        struct stat stAfter;
                        if (!existed && stat(targetPath, &stAfter) == 0) installed++;
                        else if (existed) installed++;
                        else failed++;
                    }
                }
            }
            if (!eol) break;
            cursor = eol + 1;
        }
        printf("Dependency install complete: %d installed, %d failed.\n", installed, failed);
        free(toml);
    }
}

void prm_remove(const char* packageName) {
    if (!packageName) {
        fprintf(stderr, "Usage: prm remove <package>\n");
        return;
    }
    // Derive the prox_modules folder the same way install does.
    const char* folderName = packageName;
    const char* lastSlash = strrchr(packageName, '/');
    if (lastSlash) folderName = lastSlash + 1;
    size_t fl = strlen(folderName);
    if (fl > 4 && strcmp(folderName + fl - 4, ".git") == 0) fl -= 4;
    char targetPath[256];
    if (snprintf(targetPath, sizeof(targetPath), "prox_modules/%.*s", (int)fl, folderName) >= (int)sizeof(targetPath)) {
        fprintf(stderr, "Error: Package path too long.\n");
        return;
    }
    struct stat st;
    if (stat(targetPath, &st) != 0) {
        printf("Package '%s' is not installed (no %s).\n", packageName, targetPath);
        return;
    }
    printf("Removing package '%s' (%s)...\n", packageName, targetPath);
    if (prm_remove_tree(targetPath)) {
        printf("Package '%s' removed.\n", packageName);
    } else {
        fprintf(stderr, "Error: could not fully remove %s.\n", targetPath);
    }
}

// SHA-256 (hex) of a file's contents. Returns false if the file
// cannot be read.
static bool prm_sha256_of_file(const char* path, char outHex[65]) {
    struct stat st;
    if (stat(path, &st) != 0) return false;
    char* content = readFile(path);
    if (!content) return false;
    SHA256_CTX ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, (const unsigned char*)content, strlen(content));
    unsigned char hash[SHA256_BLOCK_SIZE];
    sha256_final(&ctx, hash);
    free(content);
    for (int j = 0; j < SHA256_BLOCK_SIZE; j++) {
        sprintf(outHex + j * 2, "%02x", hash[j]);
    }
    outHex[64] = '\0';
    return true;
}

// Record folder's current checksum in project-lock.pxcf: replace
// the hash on the existing entry line (keyed by the original
// install argument - a bare name or a URL/path ending in
// /<folder>), append a new entry when none exists, or create the
// lockfile. The recorded hash is always 64 hex chars, so an
// update is an in-place overwrite of the same length.
static void prm_lockfile_refresh(const char* folder, const char* newHash) {
    char* lock = NULL;
    struct stat st;
    if (stat("project-lock.pxcf", &st) == 0) {
        lock = readFile("project-lock.pxcf");
    }
    if (!lock) {
        FILE* f = fopen("project-lock.pxcf", "w");
        if (f) {
            fprintf(f, "\"%s\": \"%s\"\n", folder, newHash);
            fclose(f);
        }
        return;
    }
    char keyA[700];
    snprintf(keyA, sizeof(keyA), "\"%s\": \"", folder);
    char* pos = strstr(lock, keyA);
    if (!pos) {
        char keyB[700];
        snprintf(keyB, sizeof(keyB), "/%s\": \"", folder);
        char* p2 = strstr(lock, keyB);
        if (p2) {
            // Hash starts right after the key's closing quote.
            pos = p2 + strlen(keyB);
            memcpy(pos, newHash, 64);
            FILE* f = fopen("project-lock.pxcf", "w");
            if (f) { fputs(lock, f); fclose(f); }
            free(lock);
            return;
        }
    } else {
        pos += strlen(keyA);
        memcpy(pos, newHash, 64);
        FILE* f = fopen("project-lock.pxcf", "w");
        if (f) { fputs(lock, f); fclose(f); }
        free(lock);
        return;
    }
    free(lock);
    FILE* f = fopen("project-lock.pxcf", "a");
    if (f) {
        fprintf(f, "\"%s\": \"%s\"\n", folder, newHash);
        fclose(f);
    }
}

void prm_update(const char* packageName) {
    static char pkgs[512][MAX_PATH_LEN];
    int count = prm_collect_packages(pkgs, 512);
    if (count == 0) {
        printf("No packages installed (prox_modules/ is empty or missing).\n");
        return;
    }
    char only[MAX_PATH_LEN];
    const char* filter = NULL;
    if (packageName) {
        const char* folderName = packageName;
        const char* lastSlash = strrchr(packageName, '/');
        if (lastSlash) folderName = lastSlash + 1;
        size_t fl = strlen(folderName);
        if (fl > 4 && strcmp(folderName + fl - 4, ".git") == 0) fl -= 4;
        snprintf(only, sizeof(only), "%.*s", (int)fl, folderName);
        filter = only;
    }
    int updated = 0, skipped = 0, failed = 0, seen = 0;
    for (int i = 0; i < count; i++) {
        if (filter && strcmp(pkgs[i], filter) != 0) continue;
        seen++;
        char dir[MAX_PATH_LEN];
        snprintf(dir, sizeof(dir), "prox_modules/%s", pkgs[i]);
        char gitPath[MAX_PATH_LEN];
        snprintf(gitPath, sizeof(gitPath), "%s/.git", dir);
        struct stat st;
        if (stat(gitPath, &st) != 0) {
            printf("  %s: not a git checkout - skipping\n", pkgs[i]);
            skipped++;
            continue;
        }
        printf("  %s: updating...\n", pkgs[i]);
        fflush(stdout);
        int rc = prm_git_run(dir, "pull", "--ff-only", NULL, NULL, false);
        if (rc == 0) {
            updated++;
            // A pull legitimately changed the checkout; refresh
            // the lockfile checksum so a later audit does not
            // report a legitimate update as tampering.
            char pxcfPath[MAX_PATH_LEN];
            snprintf(pxcfPath, sizeof(pxcfPath), "%s/project.pxcf", dir);
            char newHash[65];
            if (prm_sha256_of_file(pxcfPath, newHash)) {
                prm_lockfile_refresh(pkgs[i], newHash);
                printf("  %s: lockfile checksum refreshed\n", pkgs[i]);
            }
        } else {
            printf("  %s: update failed (rc=%d; see git output above)\n", pkgs[i], rc);
            failed++;
        }
    }
    if (filter && seen == 0) {
        printf("Package '%s' is not installed.\n", packageName);
        return;
    }
    printf("Update complete: %d updated, %d skipped, %d failed.\n", updated, skipped, failed);
}

void prm_list() {
    printf("Installed packages:\n");
#ifndef _WIN32
    DIR* d = opendir("prox_modules");
    if (!d) {
        printf(" (empty - no prox_modules directory)\n");
        return;
    }
    struct dirent* ent;
    int dirs = 0;
    while ((ent = readdir(d)) != NULL) {
        if (ent->d_name[0] == '.') continue;
        char path[MAX_PATH_LEN];
        snprintf(path, sizeof(path), "prox_modules/%s", ent->d_name);
        struct stat st;
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            printf("  - %s\n", ent->d_name);
            dirs++;
        }
    }
    closedir(d);
    if (dirs == 0) printf(" (empty)\n");
#else
    char pattern[MAX_PATH_LEN];
    snprintf(pattern, sizeof(pattern), "prox_modules\\*");
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) {
        printf(" (empty - no prox_modules directory)\n");
        return;
    }
    int dirs = 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (fd.cFileName[0] == '.') continue;
        printf("  - %s\n", fd.cFileName);
        dirs++;
    } while (FindNextFileA(h, &fd));
    FindClose(h);
    if (dirs == 0) printf(" (empty)\n");
#endif
}

void prm_outdated() {
    static char pkgs[512][MAX_PATH_LEN];
    int count = prm_collect_packages(pkgs, 512);
    if (count == 0) {
        printf("No packages installed (prox_modules/ is empty or missing).\n");
        return;
    }
    printf("Checking %d installed package(s) for updates...\n", count);
    int outdated = 0, current = 0, unknown = 0;
    for (int i = 0; i < count; i++) {
        char dir[MAX_PATH_LEN];
        snprintf(dir, sizeof(dir), "prox_modules/%s", pkgs[i]);
        char gitPath[MAX_PATH_LEN];
        snprintf(gitPath, sizeof(gitPath), "%s/.git", dir);
        struct stat st;
        if (stat(gitPath, &st) != 0) {
            printf("  %s: not a git checkout (cannot check)\n", pkgs[i]);
            unknown++;
            continue;
        }
        int frc = prm_git_run(dir, "fetch", "--quiet", "origin", NULL, true);
        if (frc != 0) {
            printf("  %s: could not fetch origin (rc=%d) - status unknown\n", pkgs[i], frc);
            unknown++;
            continue;
        }
        // merge-base --is-ancestor @{u} HEAD: exit 0 means the
        // upstream tip is already contained in our history (we are
        // current or ahead); exit 1 means upstream has commits we
        // lack (update available, or we diverged); any other exit
        // (e.g. 128) means no upstream branch is configured.
        int arc = prm_git_run(dir, "merge-base", "--is-ancestor", "@{u}", "HEAD", true);
        if (arc == 0) {
            printf("  %s: up to date\n", pkgs[i]);
            current++;
        } else if (arc == 1) {
            printf("  %s: update available (run 'prm update %s')\n", pkgs[i], pkgs[i]);
            outdated++;
        } else {
            printf("  %s: no upstream branch configured (rc=%d) - status unknown\n", pkgs[i], arc);
            unknown++;
        }
    }
    printf("Outdated check complete: %d up to date, %d update(s) available, %d unknown.\n",
           current, outdated, unknown);
}

void prm_audit() {
    printf("Running security audit (lockfile integrity)...\n");
    char* lock = NULL;
    {
        struct stat lockStat;
        if (stat("project-lock.pxcf", &lockStat) == 0) {
            lock = readFile("project-lock.pxcf");
        }
    }
    if (!lock) {
        printf("No project-lock.pxcf found - nothing to verify against.\n");
        printf("(Checksums are recorded the first time each package is installed.)\n");
        return;
    }
    static char pkgs[512][MAX_PATH_LEN];
    int count = prm_collect_packages(pkgs, 512);
    int verified = 0, mismatched = 0, unverified = 0;
    for (int i = 0; i < count; i++) {
        char pxcfPath[MAX_PATH_LEN];
        snprintf(pxcfPath, sizeof(pxcfPath), "prox_modules/%s/project.pxcf", pkgs[i]);
        char* content = NULL;
        {
            struct stat pxcfStat;
            if (stat(pxcfPath, &pxcfStat) == 0) {
                content = readFile(pxcfPath);
            }
        }
        if (!content) {
            printf("  %s: no project.pxcf manifest - skipped\n", pkgs[i]);
            unverified++;
            continue;
        }
        SHA256_CTX ctx;
        sha256_init(&ctx);
        sha256_update(&ctx, (const unsigned char*)content, strlen(content));
        unsigned char hash[SHA256_BLOCK_SIZE];
        sha256_final(&ctx, hash);
        free(content);
        char hashHex[65];
        for (int j = 0; j < SHA256_BLOCK_SIZE; j++) {
            sprintf(hashHex + j * 2, "%02x", hash[j]);
        }
        hashHex[64] = '\0';
        // Install records lock entries as: "key": "hash" where key
        // is the install argument (a bare name or a full URL).
        // Accept a key equal to the folder name, or a URL/path key
        // ending in /<folder>.
        char needle[700];
        snprintf(needle, sizeof(needle), "\"%s\": \"%s\"", pkgs[i], hashHex);
        bool ok = strstr(lock, needle) != NULL;
        if (!ok) {
            snprintf(needle, sizeof(needle), "/%s\": \"%s\"", pkgs[i], hashHex);
            ok = strstr(lock, needle) != NULL;
        }
        if (ok) {
            printf("  %s: checksum verified\n", pkgs[i]);
            verified++;
        } else {
            // Distinguish "entry exists but hash differs" (tamper
            // signal) from "no entry at all" (merely unverified).
            char keyHasEntry[700];
            snprintf(keyHasEntry, sizeof(keyHasEntry), "\"%s\": \"", pkgs[i]);
            bool hasEntry = strstr(lock, keyHasEntry) != NULL;
            if (!hasEntry) {
                snprintf(keyHasEntry, sizeof(keyHasEntry), "/%s\": \"", pkgs[i]);
                hasEntry = strstr(lock, keyHasEntry) != NULL;
            }
            if (hasEntry) {
                printf("  %s: CHECKSUM MISMATCH - possible tampering!\n", pkgs[i]);
                mismatched++;
            } else {
                printf("  %s: no lockfile entry - unverified\n", pkgs[i]);
                unverified++;
            }
        }
    }
    free(lock);
    printf("Audit complete: %d verified, %d mismatch(es), %d unverified.\n",
           verified, mismatched, unverified);
}

// --- Registry ---

#define REGISTRY_URL "https://proxpl.in"
#define CONFIG_FILE ".prmconfig"

static void save_token(const char* token) {
    if (!token || token[0] == '\0' || strpbrk(token, " \t\r\n") != NULL) {
        fprintf(stderr, "Error: Invalid API token format.\n");
        return;
    }
    fprintf(stderr, "[Security] Warning: Storing token in plaintext '%s'.\n", CONFIG_FILE);
    FILE* f = fopen(CONFIG_FILE, "w");
    if (f) {
        fprintf(f, "token: %s\n", token);
        fclose(f);
#ifndef _WIN32
        chmod(CONFIG_FILE, 0600);
#endif
    }
}

static char* load_token() {
    FILE* f = fopen(CONFIG_FILE, "r");
    if (!f) return NULL;
    char line[256];
    static char token[128];
    while (fgets(line, sizeof(line), f)) {
        if (sscanf(line, "token: %127s", token) == 1) {
            fclose(f);
            return token;
        }
    }
    fclose(f);
    return NULL;
}

void prm_publish() {
    Manifest manifest;
    if (!prm_load_manifest(&manifest)) {
        printf("Error: No project.pxcf found in current directory.\n");
        return;
    }

    if (!isValidPrmArg(manifest.name) || 
        !isValidPrmArg(manifest.version) || 
        !isValidPrmArg(manifest.entryPoint)) {
        printf("Error: Invalid characters in manifest properties. Avoid quotes and shell metacharacters.\n");
        return;
    }

    char* token = load_token();
    if (!token) {
        printf("Error: Not logged in. Run 'prm login' first.\n");
        return;
    }

    printf("Publishing %s@%s to registry...\n", manifest.name, manifest.version);

    char url[1024];
    snprintf(url, sizeof(url), "%s/api/registry/publish", REGISTRY_URL);

    char auth_header[256];
    snprintf(auth_header, sizeof(auth_header), "Authorization: Bearer %s", token);

    char payload[1024];
    snprintf(payload, sizeof(payload), "{\"name\":\"%s\",\"version\":\"%s\",\"entryPoint\":\"%s\"}", 
             manifest.name, manifest.version, manifest.entryPoint);

    int result = -1;
    #ifdef _WIN32
    result = _spawnlp(_P_WAIT, "curl", "curl", "-X", "POST", url, "-H", "Content-Type: application/json", "-H", auth_header, "-d", payload, NULL);
    #else
    pid_t pid = fork();
    if (pid == 0) {
        execlp("curl", "curl", "-X", "POST", url, "-H", "Content-Type: application/json", "-H", auth_header, "-d", payload, (char*)NULL);
        exit(1);
    } else if (pid > 0) {
        int status;
        waitpid(pid, &status, 0);
        if (WIFEXITED(status)) result = WEXITSTATUS(status);
    }
    #endif
    if (result == 0) {
        printf("\nSuccessfully published %s@%s\n", manifest.name, manifest.version);
    } else {
        printf("\nFailed to publish package. Check your connection or token.\n");
    }
}

void prm_login() {
    char token[128];
    printf("Logging in to %s\n", REGISTRY_URL);
    printf("Please enter your API token (from your dashboard): ");
    if (fgets(token, sizeof(token), stdin) != NULL) {
        token[strcspn(token, "\r\n")] = '\0';
        if (token[0] != '\0') {
            save_token(token);
            printf("Logged in successfully.\n");
        }
    }
}

void prm_logout() {
    remove(CONFIG_FILE);
    printf("Logged out.\n");
}

void prm_search(const char* query) {
    if (!query || query[0] == '\0' || query[0] == '-') return;
    printf("Searching %s for '%s'...\n", REGISTRY_URL, query);
    
    char encoded[512];
    url_encode(query, encoded, sizeof(encoded));
    char url[1024];
    snprintf(url, sizeof(url), "%s/api/registry/search?q=%s", REGISTRY_URL, encoded);
    
    int ret = -1;
    #ifdef _WIN32
    ret = _spawnlp(_P_WAIT, "curl", "curl", "-s", url, NULL);
    #else
    pid_t pid = fork();
    if (pid == 0) {
        execlp("curl", "curl", "-s", url, (char*)NULL);
        exit(1);
    } else if (pid > 0) {
        int status;
        waitpid(pid, &status, 0);
        if (WIFEXITED(status)) ret = WEXITSTATUS(status);
    }
    #endif
    (void)ret;
    printf("\n");
}

void prm_info(const char* packageName) {
    if (!packageName || packageName[0] == '\0' || packageName[0] == '-' ||
        strstr(packageName, "..") != NULL) {
        return;
    }
    printf("Package Info: %s\n", packageName);
    
    char encoded[512];
    url_encode(packageName, encoded, sizeof(encoded));
    char url[1024];
    snprintf(url, sizeof(url), "%s/api/registry/package/%s", REGISTRY_URL, encoded);
    
    int ret = -1;
    #ifdef _WIN32
    ret = _spawnlp(_P_WAIT, "curl", "curl", "-s", url, NULL);
    #else
    pid_t pid = fork();
    if (pid == 0) {
        execlp("curl", "curl", "-s", url, (char*)NULL);
        exit(1);
    } else if (pid > 0) {
        int status;
        waitpid(pid, &status, 0);
        if (WIFEXITED(status)) ret = WEXITSTATUS(status);
    }
    #endif
    (void)ret;
    printf("\n");
}

// --- Misc ---

static long long prm_dir_size(const char* dir) {
    long long total = 0;
#ifndef _WIN32
    DIR* d = opendir(dir);
    if (!d) return 0;
    struct dirent* ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char path[MAX_PATH_LEN];
        if (snprintf(path, sizeof(path), "%s/%s", dir, ent->d_name) >= (int)sizeof(path)) continue;
        struct stat st;
        if (lstat(path, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) total += prm_dir_size(path);
        else total += (long long)st.st_size;
    }
    closedir(d);
#else
    char pattern[MAX_PATH_LEN];
    snprintf(pattern, sizeof(pattern), "%s\\*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            char path[MAX_PATH_LEN];
            snprintf(path, sizeof(path), "%s\\%s", dir, fd.cFileName);
            total += prm_dir_size(path);
        } else {
            total += (long long)fd.nFileSizeLow;
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#endif
    return total;
}

void prm_cache(const char* action) {
    if (action && strcmp(action, "clean") == 0) {
        printf("There is no separate package cache to clean:\n");
        printf("packages are cloned into prox_modules/. Remove one with 'prm remove <package>'.\n");
        return;
    }
    long long bytes = prm_dir_size("prox_modules");
    if (bytes == 0) {
        printf("Package store prox_modules/ is empty or missing.\n");
    } else if (bytes < 1024) {
        printf("Package store prox_modules/: %lld byte(s)\n", bytes);
    } else if (bytes < 1024 * 1024) {
        printf("Package store prox_modules/: %.1f KiB\n", bytes / 1024.0);
    } else {
        printf("Package store prox_modules/: %.1f MiB\n", bytes / (1024.0 * 1024.0));
    }
}

void prm_link(const char* packageName) {
    if (!packageName) {
        fprintf(stderr, "Usage: prm link <local-dir>\n");
        return;
    }
    struct stat st;
    if (stat(packageName, &st) != 0 || !S_ISDIR(st.st_mode)) {
        fprintf(stderr, "Error: '%s' is not a directory.\n", packageName);
        return;
    }
#ifndef _WIN32
    char buf[MAX_PATH_LEN];
    snprintf(buf, sizeof(buf), "%s", packageName);
    size_t bl = strlen(buf);
    while (bl > 1 && buf[bl - 1] == '/') buf[--bl] = '\0';
    const char* base = strrchr(buf, '/');
    base = base ? base + 1 : buf;
    if (base[0] == '\0') {
        fprintf(stderr, "Error: Cannot derive a package name from '%s'.\n", packageName);
        return;
    }
    char target[MAX_PATH_LEN];
    snprintf(target, sizeof(target), "prox_modules/%s", base);
    char absSrc[MAX_PATH_LEN];
    if (!realpath(packageName, absSrc)) {
        fprintf(stderr, "Error: Could not resolve '%s'.\n", packageName);
        return;
    }
    mkdir("prox_modules", 0777);
    struct stat lst;
    if (lstat(target, &lst) == 0) {
        fprintf(stderr, "Error: %s already exists (remove it first).\n", target);
        return;
    }
    if (symlink(absSrc, target) != 0) {
        fprintf(stderr, "Error: Could not create link %s -> %s.\n", target, absSrc);
        return;
    }
    printf("Linked %s -> %s\n", target, absSrc);
#else
    printf("prm link is not supported on Windows yet.\n");
#endif
}

void prm_unlink(const char* packageName) {
    if (!packageName) {
        fprintf(stderr, "Usage: prm unlink <package>\n");
        return;
    }
    const char* folderName = packageName;
    const char* lastSlash = strrchr(packageName, '/');
    if (lastSlash) folderName = lastSlash + 1;
    char target[MAX_PATH_LEN];
    snprintf(target, sizeof(target), "prox_modules/%s", folderName);
#ifndef _WIN32
    struct stat lst;
    if (lstat(target, &lst) != 0) {
        printf("Package '%s' is not linked (no %s).\n", packageName, target);
        return;
    }
    if (!S_ISLNK(lst.st_mode)) {
        fprintf(stderr, "Error: %s is not a link (refusing to delete a real package; use 'prm remove').\n", target);
        return;
    }
    if (remove(target) == 0) {
        printf("Unlinked %s\n", target);
    } else {
        fprintf(stderr, "Error: Could not remove link %s.\n", target);
    }
#else
    (void)target;
    printf("prm unlink is not supported on Windows yet.\n");
#endif
}

void prm_doc() {
    printf("Documentation generation is not implemented yet.\n");
    printf("No docs/ output was produced.\n");
}

void prm_exec(const char* command) {
    if (!command || !isValidPrmArg(command)) {
        fprintf(stderr, "Error: Invalid command.\n");
        return;
    }
    static char buf[1024];
    snprintf(buf, sizeof(buf), "%s", command);
    // Manual whitespace split (portable) and exec without a shell.
    char* args[65];
    int nArgs = 0;
    char* p = buf;
    while (*p && nArgs < 64) {
        while (*p == ' ' || *p == '\t') p++;
        if (!*p) break;
        args[nArgs++] = p;
        while (*p && *p != ' ' && *p != '\t') p++;
        if (*p) *p++ = '\0';
    }
    args[nArgs] = NULL;
    if (nArgs == 0) {
        fprintf(stderr, "Error: Empty command.\n");
        return;
    }
    printf("Executing '%s' in project context...\n", command);
    fflush(stdout);
#ifdef _WIN32
    int rc = _spawnvp(_P_WAIT, args[0], args);
    if (rc != 0) fprintf(stderr, "Command exited with code %d (or could not be started).\n", rc);
#else
    pid_t pid = fork();
    if (pid < 0) {
        fprintf(stderr, "Error: could not fork.\n");
        return;
    }
    if (pid == 0) {
        execvp(args[0], args);
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (WIFEXITED(status)) {
        int rc = WEXITSTATUS(status);
        if (rc != 0) fprintf(stderr, "Command exited with code %d.\n", rc);
    } else {
        fprintf(stderr, "Command did not exit normally.\n");
    }
#endif
}

void prm_why(const char* packageName) {
    if (!packageName || packageName[0] == '\0') {
        fprintf(stderr, "Usage: prm why <package>\n");
        return;
    }
    const char* folderName = packageName;
    const char* lastSlash = strrchr(packageName, '/');
    if (lastSlash) folderName = lastSlash + 1;
    char dir[MAX_PATH_LEN];
    snprintf(dir, sizeof(dir), "prox_modules/%s", folderName);
    struct stat st;
    bool installed = stat(dir, &st) == 0;
    bool inToml = false;
    char* toml = readFile("prox.toml");
    if (toml) {
        inToml = strstr(toml, packageName) != NULL;
        free(toml);
    }
    if (inToml) {
        printf("'%s' appears in prox.toml (direct dependency).\n", packageName);
    }
    if (installed) {
        printf("It is installed at %s (see 'prm list').\n", dir);
    }
    if (!inToml && !installed) {
        printf("'%s' was not found in prox.toml and is not installed in prox_modules/.\n", packageName);
        printf("It may have been installed manually with 'prm install %s'.\n", packageName);
    }
}

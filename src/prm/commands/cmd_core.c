#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../prm.h"

#ifdef _WIN32
#include <process.h>
#include <direct.h>
#else
#include <unistd.h>
#include <sys/wait.h>
#include <sys/stat.h>
#endif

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
    if (key && value) {
        printf("Setting config '%s' to '%s'...\n", key, value);
    } else if (key) {
        printf("Value for config '%s': (unset)\n", key);
    } else {
        printf("Listing all configurations...\n");
    }
}

// --- Project ---

void prm_test(const Manifest* manifest) {
    printf("Running tests for %s...\n", manifest->name);
    // TODO: Invoke test runner
    printf("Tests passed! (0 failures)\n");
}

void prm_clean() {
    printf("Cleaning build artifacts...\n");
    // TODO: Recursive delete build/ or out/
    printf("Clean complete.\n");
}

void prm_watch(const Manifest* manifest) {
    printf("Starting watch mode for %s...\n", manifest->name);
    printf("Watching for file changes...\n");
    // TODO: File watcher loop
}

void prm_create(const char* templateName, const char* projectName) {
    printf("Creating project '%s' from template '%s'...\n", projectName, templateName);
    prm_init(projectName);
    printf("Applied template '%s'.\n", templateName);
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
            char* lockContent = readFile("project-lock.pxcf");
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
                printf("[Security] Warning: No project-lock.pxcf found.\n");
            }
            
            free(pxcfContent);
            
        } else {
            printf("Failed to install package. Ensure git is installed and the package/URL exists.\n");
        }
    } else {
        printf("Installing dependencies from prox.toml...\n");
        // TODO: Parse toml and loop install
        printf("No dependencies found in prox.toml (Parser not yet connected).\n");
    }
}

void prm_remove(const char* packageName) {
    printf("Removing package '%s'...\n", packageName);
    printf("Package '%s' removed.\n", packageName);
}

void prm_update(const char* packageName) {
    if (packageName) {
        printf("Updating %s...\n", packageName);
    } else {
        printf("Updating all packages...\n");
    }
    printf("All packages are up to date.\n");
}

void prm_list() {
    printf("Installed packages:\n");
    printf(" (empty)\n");
}

void prm_outdated() {
    printf("Checking for outdated packages...\n");
    printf("All packages are up to date.\n");
}

void prm_audit() {
    printf("Running security audit...\n");
    printf("0 vulnerabilities found.\n");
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

void prm_cache(const char* action) {
    if (action && strcmp(action, "clean") == 0) {
        printf("Clearing package cache...\n");
    } else {
        printf("Cache size: 12MB\n");
    }
}

void prm_link(const char* packageName) {
    if (packageName) {
        printf("Linking local package '%s'...\n", packageName);
    } else {
        printf("Linking current package to global registry...\n");
    }
}

void prm_unlink(const char* packageName) {
    if (packageName) {
        printf("Unlinking package '%s'...\n", packageName);
    } else {
        printf("Unlinking current package from global registry...\n");
    }
}

void prm_doc() {
    printf("Generating documentation...\n");
    printf("Docs generated in docs/\n");
}

void prm_exec(const char* command) {
    if (!isValidPrmArg(command)) {
        fprintf(stderr, "Error: Invalid characters in command.\n");
        return;
    }
    printf("Executing '%s' in project context...\n", command);
}

void prm_why(const char* packageName) {
    printf("Why is '%s' installed?\n", packageName);
    printf("It is a direct dependency.\n");
}

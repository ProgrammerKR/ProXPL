import { spawn } from 'child_process';
import path from 'path';
import { fileURLToPath } from 'url';
import { logger } from './logger.js';
import fs from 'fs-extra';

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const ROOT_DIR = path.resolve(__dirname, '../../../');

/**
 * Finds the ProXPL executable based on OS and common build locations
 */
export async function findExecutable() {
    const exeNames = process.platform === 'win32' ? ['proxpl.exe', 'proxpl'] : ['proxpl', 'proxpl.exe'];
    const dirs = [
        ROOT_DIR,
        path.join(ROOT_DIR, 'cmake-build-debug'),
        path.join(ROOT_DIR, 'cmake-build-release'),
        path.join(ROOT_DIR, 'build'),
        path.join(ROOT_DIR, 'build', 'Debug'),
        path.join(ROOT_DIR, 'build', 'Release'),
        path.join(ROOT_DIR, 'bin'),
    ];

    for (const dir of dirs) {
        for (const exe of exeNames) {
            const p = path.join(dir, exe);
            if (await fs.pathExists(p)) {
                return p;
            }
        }
    }

    return null;
}

/**
 * Runs the ProXPL executable with given arguments
 */
export async function runProXPL(args, options = {}) {
    const executable = await findExecutable();

    if (!executable) {
        logger.error('ProXPL executable not found.', 'Please build the project first using CMake.');
        process.exit(1);
    }

    logger.debug(`Executing: ${executable} ${args.join(' ')}`);

    return new Promise((resolve, reject) => {
        const child = spawn(executable, args, {
            stdio: 'inherit',
            ...options
        });

        child.on('close', (code) => {
            if (code === 0) {
                resolve();
            } else {
                reject(new Error(`ProXPL exited with code ${code}`));
            }
        });

        child.on('error', (err) => {
            reject(err);
        });
    });
}

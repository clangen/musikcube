#!/usr/bin/env node

const { readdirSync } = require('node:fs');
const path = require('node:path');
const { execFileSync, spawnSync } = require('node:child_process');
const { createInterface } = require('node:readline');

async function main() {
    const root = path.resolve(__dirname, '..');
    const workflows = readdirSync(path.join(root, '.github', 'workflows'), { withFileTypes: true })
        .filter(entry => entry.isFile() && /\.ya?ml$/i.test(entry.name))
        .map(entry => entry.name)
        .sort();
    if (!workflows.length) {
        throw new Error('No workflow files found in .github/workflows.');
    }
    const currentBranch = execFileSync('git', ['branch', '--show-current'], { cwd: root, encoding: 'utf8' }).trim();
    workflows.forEach((name, index) => console.log(`${index + 1}. ${name}`));

    const prompts = createInterface({ input: process.stdin, output: process.stdout });
    const lines = prompts[Symbol.asyncIterator]();

    async function ask(label, fallback) {
        process.stdout.write(fallback ? `${label} [${fallback}]: ` : `${label}: `);
        const { value, done } = await lines.next();
        if (done) {
            throw new Error('Input ended before both prompts were answered.');
        }
        return value.trim() || fallback;
    }

    let workflow, branch;
    try {
        const defaultWorkflow = workflows.includes('build-all-4.0.yml') ? 'build-all-4.0.yml' : workflows[0];
        while (!workflow) {
            const choice = await ask('Workflow number or filename', defaultWorkflow);
            workflow = /^\d+$/.test(choice) ? workflows[Number(choice) - 1] : workflows.find(name => name === choice);
            if (!workflow) {
                console.error('Choose a workflow from the list.');
            }
        }
        while (!branch) {
            branch = await ask('Branch', currentBranch);
        }
    } finally {
        prompts.close();
    }

    const result = spawnSync('gh', ['workflow', 'run', '-R', 'clangen/musikcube', '--ref', branch, '--', workflow], {
        stdio: 'inherit',
    });
    if (result.error) {
        throw result.error;
    }
    process.exitCode = result.status ?? 1;
}

main().catch(error => {
    console.error(error.message);
    process.exitCode = 1;
});

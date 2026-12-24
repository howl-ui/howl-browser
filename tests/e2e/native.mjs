// Talks to native.ps1. One process serves the whole test run, because starting it takes a second.
import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import { fileURLToPath } from 'node:url';

let ready = null;
const waiting = [];

function start() {
  const child = spawn('powershell', ['-NoProfile', '-ExecutionPolicy', 'Bypass', '-File', fileURLToPath(new URL('native.ps1', import.meta.url))],
    { stdio: ['pipe', 'pipe', 'inherit'] });
  child.unref();
  const lines = createInterface({ input: child.stdout });
  return new Promise(resolve => {
    waiting.push(() => resolve(child));
    lines.on('line', line => waiting.shift()?.(JSON.parse(line)));
  });
}

export async function native(request) {
  const child = await (ready ??= start());
  return new Promise((resolve, reject) => {
    waiting.push(answer => (answer?.error ? reject(new Error(answer.error)) : resolve(answer)));
    child.stdin.write(JSON.stringify(request) + '\n');
  });
}

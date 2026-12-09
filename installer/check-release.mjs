import { readFile } from 'node:fs/promises';
import { basename } from 'node:path';
import { consoles, readRelease } from './release.mjs';

// During packaging the temporary filename may not identify the console.
const [path, consoleKey] = process.argv.slice(2);
if (!path || (consoleKey && !Object.hasOwn(consoles, consoleKey))) {
  throw new Error('Usage: node check-release.mjs <archive> [switch|switch2]');
}
const target = consoleKey ? consoles[consoleKey]
  : Object.values(consoles).find(({ archive }) => archive === basename(path)) ?? consoles.switch;
const archive = await readFile(path);
const programs = await readRelease(archive.buffer.slice(archive.byteOffset, archive.byteOffset + archive.byteLength), target);
for (const [name, bytes] of programs) console.log(`${name} (${bytes.length} bytes)`);

import { consoles, readRelease } from './release.mjs';
import { ZipWriter } from './zip-writer.mjs';

const element = id => document.getElementById(id);
const consoleSelect = element('console');
const sourceButton = element('source');
const sourceInput = element('source-files');
const modButton = element('mod');
const modClearButton = element('mod-clear');
const modInput = element('mod-files');
const destinationButton = element('destination');
const installButton = element('install');
const zipButton = element('zip');
const packNspButton = element('pack-nsp');
const nspPanel = element('nsp-panel');
const nspRunButton = element('nsp-run');
const progress = element('progress');
const errors = element('errors');
const controls = [consoleSelect, sourceButton, modButton, modClearButton, destinationButton, installButton, zipButton];
// The chosen console's release and install folder (release.mjs).
let target = consoles[consoleSelect.value];
const canPickFolders = typeof showDirectoryPicker === 'function';
const canSaveFile = typeof showSaveFilePicker === 'function';
const canStreamDownload = 'serviceWorker' in navigator && typeof ReadableStream === 'function';
// The chosen Black Ops folder as a flat list: { parts: ['zone', 'x.ff'], getFile }.
// sourceHandle is set only when it came from showDirectoryPicker (Chrome, Edge).
let sourceEntries, sourceHandle, destination;
// An optional mod (custom map) folder: files relative to it, its name (the
// folder under mods/), and its handle when picked with showDirectoryPicker.
let modEntries, modName, modHandle;

if (canStreamDownload) navigator.serviceWorker.register('./sw.js').catch(() => {});

function status(message) {
  element('result').hidden = false;
  element('status').textContent = message;
}

function updateButtons() {
  // A mod on its own is added to an existing install.
  const ready = sourceEntries || modEntries;
  installButton.disabled = !(ready && destination);
  zipButton.disabled = !ready || !(canSaveFile || canStreamDownload);
  // Say what each greyed-out button still needs.
  installButton.title = installButton.disabled
    ? (ready ? 'Choose a destination first.' : 'Choose the Black Ops folder (or a mod folder) and a destination first.') : '';
  zipButton.title = zipButton.disabled ? 'Choose the Black Ops folder or a mod folder first.' : '';
  modClearButton.hidden = !modEntries;
}

function sourceReady(name) {
  element('source-label').textContent = name;
  const zones = sourceEntries.filter(({ parts }) => parts[0].toLowerCase() === 'zone' && /\.ff$/i.test(parts.at(-1))).length;
  const embeddedMods = new Set(sourceEntries
    .filter(({ parts }) => parts.length >= 3 && parts[0].toLowerCase() === 'mods')
    .map(({ parts }) => parts[1])).size;
  const modSummary = embeddedMods ? ` + ${embeddedMods} mod folder${embeddedMods === 1 ? '' : 's'}` : '';
  status(`Game folder ready (${zones} zones${modSummary}). ${destination ? 'Choose Save as ZIP or Install to folder.'
    : 'Choose Save as ZIP, or a destination to install to a folder.'}`);
}

function checkSource(entries) {
  const has = test => entries.some(({ parts }) => test(parts));
  if (!has(parts => parts[0].toLowerCase() === 'main' && parts.length > 1) ||
      !has(parts => parts[0].toLowerCase() === 'zone' && parts.length > 1) ||
      !has(parts => parts.length === 1 && parts[0].toLowerCase() === 'localization.txt')) {
    throw new Error('Choose the Black Ops folder that contains main, zone, and localization.txt.');
  }
  return entries;
}

async function listFiles(folder, path) {
  const files = [];
  for await (const [name, handle] of folder.entries()) {
    const parts = [...path, name];
    if (handle.kind === 'directory') files.push(...await listFiles(handle, parts));
    else files.push({ parts, getFile: () => handle.getFile() });
  }
  return files;
}

async function pickSource() {
  if (!canPickFolders) {
    sourceInput.click();   // <input webkitdirectory>: Firefox and Safari
    return;
  }
  try {
    const folder = await showDirectoryPicker({ id: 'openblops-read', mode: 'read' });
    status('Reading the game folder…');
    const entries = [];
    for (const name of ['main', 'zone', 'mods']) {
      try { entries.push(...await listFiles(await folder.getDirectoryHandle(name), [name])); } catch {}
    }
    try {
      const file = await folder.getFileHandle('localization.txt');
      entries.push({ parts: ['localization.txt'], getFile: () => file.getFile() });
    } catch {}
    for await (const [name, handle] of folder.entries()) {
      if (handle.kind === 'file' && /\.bmp$/i.test(name)) {
        entries.push({ parts: [name], getFile: () => handle.getFile() });
      }
    }
    sourceEntries = checkSource(entries);
    sourceHandle = folder;
    sourceReady(folder.name);
  } catch (error) {
    if (error.name !== 'AbortError') status(error.message);
  }
  updateButtons();
}

sourceInput.addEventListener('change', () => {
  try {
    const files = [...sourceInput.files];
    if (!files.length) return;
    // webkitRelativePath is "<chosen folder>/main/..."; drop the folder itself.
    const entries = files.map(file => ({
      parts: file.webkitRelativePath.split('/').slice(1),
      getFile: async () => file,
    })).filter(({ parts }) => parts.length);
    sourceEntries = checkSource(entries);
    sourceHandle = null;
    sourceReady(files[0].webkitRelativePath.split('/')[0]);
  } catch (error) {
    sourceEntries = null;
    status(error.message);
  }
  updateButtons();
});

// A mod is copied to switch/<console folder>/mods/<folder name>/, where the
// Zombies CUSTOM MAPS screen finds it. Logs and linker temp/backup files the
// PC tools wrote into the mod folder are left out, as are .kbz files: every
// zone is converted again.
const skippedModFile = name => /\.(log|dmp|mdmp|kbz|files)$/i.test(name) || /\.iwd\.(tmp|old)$/i.test(name);
const isModZoneEntry = ({ parts }) =>
  (parts.length === 1 && /^mod([1-7])?\.ff$/i.test(parts[0])) ||
  (parts.length >= 2 && parts[0].toLowerCase() === 'zone' && /\.ff$/i.test(parts.at(-1)));

function modReady(entries, name, handle) {
  const files = entries.filter(({ parts }) => parts.length && !skippedModFile(parts.at(-1)));
  if (!files.some(isModZoneEntry)) {
    throw new Error('Choose a mod folder with mod.ff (mod1..7.ff) or zone/*.ff (for example mods/Nuketown).');
  }
  if (!name || /[\\/:*?"<>|]/.test(name)) throw new Error('The mod folder needs a plain folder name.');
  modEntries = files;
  modName = name;
  modHandle = handle;
  const zones = files.filter(({ parts }) => /\.ff$/i.test(parts.at(-1))).length;
  element('mod-label').textContent = `${name}: ${zones} zone${zones === 1 ? '' : 's'}, installs to mods/${name}/.`;
  status(sourceEntries
    ? `Mod ${name} ready. It is installed with the game.`
    : `Mod ${name} ready. Without a game folder, only the mod is packaged: add it to an existing install.`);
}

function clearMod() {
  modEntries = modName = modHandle = null;
  modInput.value = '';
  element('mod-label').textContent = 'A mod or custom map folder containing mod.ff. On its own, it is added to an existing install.';
  updateButtons();
}

async function pickMod() {
  if (!canPickFolders) {
    modInput.click();
    return;
  }
  try {
    const folder = await showDirectoryPicker({ id: 'openblops-mod', mode: 'read' });
    status('Reading the mod folder…');
    modReady(await listFiles(folder, []), folder.name, folder);
  } catch (error) {
    if (error.name !== 'AbortError') status(error.message);
  }
  updateButtons();
}

modInput.addEventListener('change', () => {
  try {
    const files = [...modInput.files];
    if (!files.length) return;
    const entries = files.map(file => ({
      parts: file.webkitRelativePath.split('/').slice(1),
      getFile: async () => file,
    }));
    modReady(entries, files[0].webkitRelativePath.split('/')[0], null);
  } catch (error) {
    status(error.message);
  }
  updateButtons();
});

function showTarget() {
  element('console-label').textContent = `Installs to switch/${target.folder}/.`;
  element('output-path').textContent = `switch/${target.folder}/`;
  if (destination) element('destination-label').textContent = `${destination.name}/switch/${target.folder}/`;
}

consoleSelect.addEventListener('change', () => {
  target = consoles[consoleSelect.value];
  showTarget();
});

// The site carries a console's release only when the latest GitHub release has it.
async function checkConsoles() {
  for (const option of consoleSelect.options) {
    const { archive, name } = consoles[option.value];
    const response = await fetch(`./release/${archive}`, { method: 'HEAD', cache: 'no-cache' }).catch(() => null);
    if (response && !response.ok) {
      option.disabled = true;
      option.textContent = `${name} (not in the latest release)`;
    }
  }
  const available = [...consoleSelect.options].find(option => !option.disabled);
  if (consoleSelect.selectedOptions[0]?.disabled && available) {
    consoleSelect.value = available.value;
    target = consoles[consoleSelect.value];
    showTarget();
  }
}

async function pickDestination() {
  try {
    destination = await showDirectoryPicker({ id: 'openblops-readwrite', mode: 'readwrite' });
    element('destination-label').textContent = `${destination.name}/switch/${target.folder}/`;
    status(sourceEntries ? 'Ready. Choose Install to folder.' : 'Destination set. Now choose the Black Ops folder.');
  } catch (error) {
    if (error.name !== 'AbortError') status(error.message);
  }
  updateButtons();
}

// Where the install goes: a folder (SD card or staging), or a ZIP holding
// switch/<console folder>/ to extract onto the SD card's root.
function folderSink(root) {
  return {
    async save(parts, stream) {
      let folder = root;
      for (const part of parts.slice(0, -1)) {
        folder = await folder.getDirectoryHandle(part, { create: true });
      }
      const file = await folder.getFileHandle(parts.at(-1), { create: true });
      await stream.pipeTo(await file.createWritable());
    },
    async close() {},
  };
}

function zipSink(writable, folder) {
  const zip = new ZipWriter(writable);
  return {
    save: (parts, stream) => zip.add(['switch', folder, ...parts].join('/'), stream),
    close: () => zip.close(),
  };
}

// A writable that feeds sw.js, which serves it as the download. The download
// starts through a hidden iframe: a navigation always reaches the service
// worker (an <a download> may go straight to the network in Chrome).
async function serviceWorkerWritable(name) {
  const registration = await navigator.serviceWorker.ready;
  const worker = registration.active;
  if (!worker) throw new Error('The download helper is not ready yet. Reload the page and try again.');
  const channel = new MessageChannel();
  const port = channel.port1;
  let credits = 0, cancelled = false, wake = null;
  const ready = new Promise(resolve => {
    port.onmessage = ({ data }) => {
      if (data.type === 'ready') resolve();
      else if (data.type === 'pull') credits++;
      else if (data.type === 'cancel') cancelled = true;
      if (wake) { const w = wake; wake = null; w(); }
    };
  });
  const id = crypto.randomUUID ? crypto.randomUUID() : String(Date.now()) + Math.random().toString(16).slice(2);
  worker.postMessage({ type: 'download', id, name }, [channel.port2]);
  await ready;
  const keepAlive = setInterval(() => worker.postMessage({ type: 'ping' }), 10000);
  const frame = document.createElement('iframe');
  frame.hidden = true;
  frame.src = `./download/${id}/${encodeURIComponent(name)}`;
  document.body.append(frame);

  const CHUNK = 1 << 20;
  let buffer = new Uint8Array(CHUNK), used = 0;
  const flush = async () => {
    if (!used) return;
    while (!credits && !cancelled) await new Promise(resolve => { wake = resolve; });
    if (cancelled) throw new DOMException('The download was cancelled.', 'AbortError');
    credits--;
    const chunk = buffer.slice(0, used);
    port.postMessage({ type: 'chunk', chunk: chunk.buffer }, [chunk.buffer]);
    used = 0;
  };
  return {
    async write(bytes) {
      for (let at = 0; at < bytes.length;) {
        const n = Math.min(CHUNK - used, bytes.length - at);
        buffer.set(bytes.subarray(at, at + n), used);
        used += n; at += n;
        if (used === CHUNK) await flush();
      }
    },
    async close() {
      await flush();
      port.postMessage({ type: 'close' });
      clearInterval(keepAlive);
      setTimeout(() => frame.remove(), 60000);
    },
  };
}

function convert(worker, file, pack = false) {
  return new Promise((resolve, reject) => {
    worker.onmessage = ({ data }) => data.error ? reject(new Error(data.error)) : resolve(data.output);
    worker.onerror = event => reject(new Error(event.message || 'The converter worker stopped.'));
    worker.postMessage({ file, pack });
  });
}

// Executables that load packed (zstd) zones carry this marker
// (src/database/db_kbz_storage.cpp); zones are packed only for those.
const PACKED_ZONE_MARKER = new TextEncoder().encode('openblops-kbzz-1');

function contains(bytes, needle) {
  const first = needle[0];
  for (let i = bytes.indexOf(first); i !== -1 && i <= bytes.length - needle.length; i = bytes.indexOf(first, i + 1)) {
    let j = 1;
    while (j < needle.length && bytes[i + j] === needle[j]) j++;
    if (j === needle.length) return true;
  }
  return false;
}

// The latest GitHub release, which the Pages workflow (and serve.py locally)
// publishes next to the installer: GitHub's own release downloads do not
// allow cross-origin reads, so the browser cannot fetch them directly.
async function downloadRelease(release) {
  const response = await fetch(`./release/${release.archive}`, { cache: 'no-cache' });
  if (response.status === 404) throw new Error(`The latest release has no ${release.name} build yet.`);
  if (!response.ok) {
    throw new Error(`The latest ${release.archive} could not be downloaded. Reload the page and try again.`);
  }
  return response.arrayBuffer();
}

function conversionJobs(zoneFiles) {
  const jobs = new Map();
  for (const entry of zoneFiles) {
    const name = entry.parts.at(-1);
    if (!/\.ff$/i.test(name)) continue;
    const output = name.replace(/\.ff$/i, '.kbz').toLowerCase();
    if (jobs.has(output)) {
      throw new Error(`Multiple zones would write ${output}. Select an installation with one copy of each zone.`);
    }
    jobs.set(output, entry);
  }
  if (!jobs.size) throw new Error('No .ff zones were found in the Black Ops zone folder.');
  return jobs;
}

async function install(toZip) {
  for (const control of controls) control.disabled = true;
  progress.value = 0;
  errors.replaceChildren();
  element('issues').hidden = true;
  let worker, sink;
  const release = target;
  // Without a game folder only the mod is packaged, for an existing install.
  const game = sourceEntries;
  const mod = modEntries && { entries: modEntries, name: modName, handle: modHandle };
  const zipName = game ? release.download : `${mod.name}-${release.download}`;
  try {
    let zipFile;
    if (toZip && canSaveFile) {
      zipFile = await showSaveFilePicker({
        id: 'openblops-zip', suggestedName: zipName,
        types: [{ description: 'ZIP archive', accept: { 'application/zip': ['.zip'] } }],
      });
    } else if (!toZip) {
      for (const handle of [game && sourceHandle, mod?.handle].filter(Boolean)) {
        const sourceFromDestination = await destination.resolve(handle);
        const sourceFolder = sourceFromDestination?.slice(0, 2).join('/').toLowerCase();
        if (await handle.resolve(destination) !== null ||
            Object.values(consoles).some(({ folder }) => sourceFolder === `switch/${folder.toLowerCase()}`)) {
          throw new Error('Choose an SD card or staging folder outside the Black Ops and mod folders.');
        }
      }
    }
    status(game ? 'Checking the release ZIP and game folders…' : 'Checking the release ZIP…');
    // The release also says whether zones are packed (see PACKED_ZONE_MARKER).
    const programs = await readRelease(await downloadRelease(release), release);
    const pack = [...programs.values()].every(program => contains(program, PACKED_ZONE_MARKER));
    const assets = [], placeholders = [], jobs = [];
    if (game) {
      const under = name => game.filter(({ parts }) => parts.length > 1 && parts[0].toLowerCase() === name)
        .map(({ parts, getFile }) => ({ parts: [name, ...parts.slice(1)], getFile }));
      const zoneFiles = under('zone');
      const mainFiles = under('main');
      const localization = game.find(({ parts }) => parts.length === 1 && parts[0].toLowerCase() === 'localization.txt');
      for (const [name, entry] of conversionJobs(zoneFiles)) jobs.push({ output: ['kbz', name], entry });
      assets.push(...mainFiles.filter(({ parts }) => !/\.(log|dmp|mdmp)$/i.test(parts.at(-1))));
      assets.push({ parts: ['localization.txt'], getFile: localization.getFile });
      assets.push(...game.filter(({ parts }) => parts.length === 1 && /\.bmp$/i.test(parts[0])));
      // The Switch build loads every zone from kbz/; the .ff only has to exist
      // (where it sits picks the zone's language, and DLC maps are found by it).
      // An empty file in its place saves the 3+ GB of zone data.
      placeholders.push(...zoneFiles.filter(({ parts }) => /\.ff$/i.test(parts.at(-1))));
      assets.push(...zoneFiles.filter(({ parts }) => !/\.ff$/i.test(parts.at(-1))));
      // Auto-discover and convert any mods/ folders inside the chosen PC BO1 install.
      const embeddedModFiles = under('mods').filter(({ parts }) => parts.length >= 3 && !skippedModFile(parts.at(-1)));
      for (const entry of embeddedModFiles) {
        if (!/\.ff$/i.test(entry.parts.at(-1))) assets.push(entry);
        else {
          placeholders.push(entry);
          jobs.push({ output: [...entry.parts.slice(0, -1), entry.parts.at(-1).replace(/\.ff$/i, '.kbz')], entry });
        }
      }
    }
    if (mod) {
      // A mod's zones load from the .kbz beside each .ff (DB_TryLoadKbz looks
      // there first for a mod folder); the .ff again only has to exist.
      const files = mod.entries.map(({ parts, getFile }) => ({ parts: ['mods', mod.name, ...parts], getFile }));
      for (const entry of files) {
        if (!/\.ff$/i.test(entry.parts.at(-1))) assets.push(entry);
        else {
          placeholders.push(entry);
          jobs.push({ output: [...entry.parts.slice(0, -1), entry.parts.at(-1).replace(/\.ff$/i, '.kbz')], entry });
        }
      }
    }
    worker = new Worker('./converter-worker.js', { type: 'module' });
    await convert(worker, null);
    if (toZip) {
      sink = zipSink(canSaveFile ? await zipFile.createWritable() : await serviceWorkerWritable(zipName), release.folder);
    } else {
      const switchFolder = await destination.getDirectoryHandle('switch', { create: true });
      sink = folderSink(await switchFolder.getDirectoryHandle(release.folder, { create: true }));
    }
    let finished = 0;
    const total = assets.length + placeholders.length + jobs.length + (game ? programs.size : 0);
    const advance = () => { progress.value = ++finished / total; };
    for (const { parts, getFile } of assets) {
      status(`Copying ${parts.join('/')}…`);
      await sink.save(parts, (await getFile()).stream());
      advance();
    }
    for (const { parts } of placeholders) {
      await sink.save(parts, new Blob([]).stream());
      advance();
    }
    let failed = 0, modFailed = 0;
    for (const { output, entry: { parts, getFile } } of jobs) {
      status(`${pack ? 'Converting and compressing' : 'Converting'} ${parts.join('/')}…`);
      let converted;
      try {
        converted = await convert(worker, await getFile(), pack);
      } catch (error) {
        const issue = document.createElement('li');
        issue.textContent = `${parts.join('/')} — ${error.message}`;
        errors.append(issue);
        element('issues').hidden = false;
        failed++;
        if (parts[0] === 'mods') modFailed++;
      }
      if (converted) await sink.save(output, new Blob([converted]).stream());
      advance();
    }
    if (game) {
      for (const [name, program] of programs) {
        await sink.save([name], new Blob([program]).stream());
        advance();
      }
    }
    if (toZip) status('Finishing the ZIP…');
    await sink.close();
    sink = null;
    const modZones = mod ? jobs.filter(({ entry }) => entry.parts[0] === 'mods').length : 0;
    const gameZones = jobs.length - modZones;
    const modText = mod
      ? (modFailed
        ? ` Converted ${modZones - modFailed} of ${modZones} zones of mod ${mod.name}; the map may not load.`
        : ` Converted mod ${mod.name} (${modZones} zone${modZones === 1 ? '' : 's'}): it is listed under CUSTOM MAPS in Zombies.`)
      : '';
    let text;
    if (!game) {
      text = `${modText.trim()} ${toZip
        ? `Extract the ZIP to the root of the SD card that has switch/${release.folder}/ installed.`
        : `It is in switch/${release.folder}/mods/${mod.name}/ next to the existing install.`}`;
    } else {
      const gameFailed = failed - modFailed;
      const where = toZip
        ? `Extract the ZIP to the root of the SD card (it holds switch/${release.folder}/).`
        : 'Launch in Homebrew Menu application mode.';
      text = (gameFailed
        ? `Packaged both ${release.name} executables. Converted ${gameZones - gameFailed} of ${gameZones} zones; check the report for zones that could affect gameplay.`
        : `Packaged both ${release.name} executables and converted all ${gameZones} zones.`) + `${modText} ${where}`;
    }
    status(text);
  } catch (error) {
    if (error.name === 'AbortError') status('Cancelled.');
    else status(error.message || String(error));
  } finally {
    worker?.terminate();
    for (const control of controls) control.disabled = false;
    if (!canPickFolders) destinationButton.disabled = true;
    updateButtons();
  }
}

sourceButton.addEventListener('click', pickSource);
modButton.addEventListener('click', pickMod);
modClearButton.addEventListener('click', clearMod);
installButton.addEventListener('click', () => install(false));
zipButton.addEventListener('click', () => install(true));
if (canPickFolders) {
  destinationButton.addEventListener('click', pickDestination);
} else {
  destinationButton.disabled = true;
  element('destination-label').textContent = 'Folder install needs desktop Chrome or Edge. Use Save as ZIP here.';
}
function updateNspUi() {
  const packMode = element('nsp-pack-mode')?.value || 'split';
  const plat = element('nsp-platform')?.value || 'switch1';
  const noMods = Boolean(element('nsp-no-mods')?.checked);
  const needAssets = packMode !== 'launchers';
  const needLaunchers = packMode !== 'assets';
  const isMulti = packMode === 'split' || (needLaunchers && plat === 'both');

  const setHidden = (id, hide) => {
    const el = element(id);
    if (el) el.hidden = hide;
  };
  setHidden('nsp-game-dir-row', !needAssets);
  setHidden('nsp-kbzz-wrap', !needAssets);
  setHidden('nsp-no-mods-wrap', !needAssets);
  setHidden('nsp-platform-row', !needLaunchers);
  setHidden('nsp-all-cores-wrap', !needLaunchers);
  setHidden('nsp-subsdks-row', !needLaunchers);

  const files = [];
  if (packMode === 'split' || packMode === 'assets') {
    files.push('OpenBLOPS-Assets.nsp');
  }
  if (packMode === 'split' || packMode === 'launchers') {
    if (plat === 'switch1' || plat === 'both') files.push('OpenBLOPS-NX.nsp');
    if (plat === 'switch2' || plat === 'both') files.push('OpenBLOPS-NX2.nsp');
  } else if (packMode === 'all') {
    const suffix = noMods ? 'Base-Clean-LZ4.nsp' : 'Complete-LZ4.nsp';
    if (plat === 'switch1' || plat === 'both') files.push(`OpenBLOPS-NX-${suffix}`);
    if (plat === 'switch2' || plat === 'both') files.push(`OpenBLOPS-NX2-${suffix}`);
  }

  const outLabel = element('nsp-out-label');
  const outInput = element('nsp-out-path');
  if (outLabel) {
    outLabel.textContent = isMulti
      ? 'Destination folder where the generated NSP files will be saved.'
      : 'Destination folder or .nsp file path.';
  }
  if (outInput) {
    outInput.placeholder = isMulti ? 'C:\\Output' : `C:\\Output\\${files[0] || 'OpenBLOPS-NX.nsp'}`;
  }
  const preview = element('nsp-preview');
  if (preview) {
    preview.textContent = `Will create: ${files.join(' + ')}`;
  }
}

async function checkNspBridge() {
  if (!packNspButton) return;
  try {
    const res = await fetch('./api/pack-nsp', { method: 'GET', cache: 'no-cache' });
    if (res.ok) {
      packNspButton.hidden = false;
      const data = await res.json();
      const outInput = element('nsp-out-path');
      const keysInput = element('nsp-keys-path');
      const platSelect = element('nsp-platform');
      if (outInput && !outInput.value && data.defaultOutDir) outInput.value = data.defaultOutDir;
      if (keysInput && !keysInput.value && data.defaultKeysPath) keysInput.value = data.defaultKeysPath;
      if (platSelect) platSelect.value = consoleSelect.value === 'switch2' ? 'switch2' : 'switch1';
      updateNspUi();
    }
  } catch {}
}

if (packNspButton && nspPanel) {
  packNspButton.addEventListener('click', () => {
    nspPanel.hidden = !nspPanel.hidden;
    if (!nspPanel.hidden) updateNspUi();
  });
}

for (const id of ['nsp-pack-mode', 'nsp-platform', 'nsp-no-mods']) {
  const el = element(id);
  if (el) el.addEventListener('change', updateNspUi);
}
if (consoleSelect) {
  consoleSelect.addEventListener('change', () => {
    const platSelect = element('nsp-platform');
    if (platSelect && platSelect.value !== 'both') {
      platSelect.value = consoleSelect.value === 'switch2' ? 'switch2' : 'switch1';
      updateNspUi();
    }
  });
}

if (nspRunButton) {
  nspRunButton.addEventListener('click', async () => {
    const packMode = element('nsp-pack-mode')?.value || 'split';
    const platform = element('nsp-platform')?.value || (consoleSelect.value === 'switch2' ? 'switch2' : 'switch1');
    const gameDir = element('nsp-game-dir')?.value?.trim() || '';
    const outPath = element('nsp-out-path')?.value?.trim();
    const keysPath = element('nsp-keys-path')?.value?.trim();
    if ((packMode !== 'launchers' && !gameDir) || !outPath || !keysPath) {
      element('nsp-status').textContent = packMode === 'launchers'
        ? 'Enter Output Path and Switch prod.keys Path.'
        : 'Enter Local BO1 Folder, Output Path, and Switch prod.keys Path.';
      return;
    }
    nspRunButton.disabled = true;
    element('nsp-status').textContent = packMode === 'launchers'
      ? 'Packing Console Launcher NSP(s)...'
      : 'Packing Horizon 12.0+ KBZZ+LZ4 NSP(s)... (this may take a few minutes)';
    try {
      const res = await fetch('./api/pack-nsp', {
        method: 'POST',
        headers: { 'Content-Type': 'application/json' },
        body: JSON.stringify({
          platform,
          packMode,
          gameDir,
          outPath,
          keysPath,
          kbzz: element('nsp-kbzz') ? Boolean(element('nsp-kbzz').checked) : true,
          kbzZstdLevel: Number(element('nsp-kbz-level')?.value || 9),
          allCores: Boolean(element('nsp-all-cores')?.checked),
          noMods: Boolean(element('nsp-no-mods')?.checked),
          withSubsdks: element('nsp-with-subsdks')?.value || 'none',
        }),
      });
      const data = await res.json();
      if (!res.ok || !data.ok) {
        element('nsp-status').textContent = `Pack failed: ${data.error || res.statusText}`;
      } else if (Array.isArray(data.outputs) && data.outputs.length > 0) {
        const summary = data.outputs.map((o) => `${o.name} (${o.size})`).join(' + ');
        element('nsp-status').textContent = `Success! Built ${summary}.`;
      } else {
        element('nsp-status').textContent = `Success! Built ${data.outPath} (${data.sizeGib} GiB).`;
      }
    } catch (err) {
      element('nsp-status').textContent = `Request failed: ${err.message || String(err)}`;
    } finally {
      nspRunButton.disabled = false;
    }
  });
}

showTarget();
checkConsoles();
checkNspBridge();
updateButtons();

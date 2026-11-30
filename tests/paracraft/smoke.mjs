// Run from cua_repl with createSmoke(app, runDir). Coordinates are screenshot pixels.
import { mkdir, readFile, writeFile } from 'node:fs/promises';
import { join } from 'node:path';

const click = (x, y, options) => ['click', [x, y], options];
const key = (name, options) => ['pressKey', name, options];
const right = (x, y) => click(x, y, { mouseButton: 'right' });

function screenshotDimensions(bytes) {
  if (bytes.subarray(0, 8).equals(Buffer.from('89504e470d0a1a0a', 'hex'))) {
    return [bytes.readUInt32BE(16), bytes.readUInt32BE(20)];
  }
  if (bytes.readUInt16BE(0) === 0xffd8) {
    for (let offset = 2; offset + 9 < bytes.length;) {
      const marker = bytes.readUInt16BE(offset);
      if ([0xffc0, 0xffc1, 0xffc2].includes(marker)) {
        return [bytes.readUInt16BE(offset + 7), bytes.readUInt16BE(offset + 5)];
      }
      if (marker === 0xffda || (marker & 0xff00) !== 0xff00) break;
      offset += 2 + bytes.readUInt16BE(offset + 2);
    }
  }
  throw new Error('Unrecognized screenshot format');
}

export const batches = {
  onboarding: [
    ['welcome', [], ['3D CREATIVE WORLD'], 'FrontPageStage'],
    ['language', [click(2300, 130)], ['English']],
    ['english', [click(2200, 272)], ['Sign In', 'Create Offline']],
    ['empty-login', [click(1280, 956)], ['/(username|login name|account).*password|incorrect|invalid|wrong/i']],
    ['graphics', [click(170, 130)], ['Live Stage Lighting', 'Standard']],
    ['offline', [click(170, 130), click(1382, 1090)], ['Local Worlds', 'New Local World']],
  ],
  creation: [
    ['terrain', [click(2028, 390)], ['Choose Terrain or Template', 'Small Flat World', 'Floating Islands']],
    ['world-form', [click(1635, 950)], ['World Name', 'Create and Enter World']],
    ['empty-name', [click(1425, 1073)], ['Please enter the world name']],
    ['name-entry', [click(1609, 914), click(1190, 978), key('q'), key('a')], ['/^qa$/i']],
    ['world-created', [click(1425, 1073)], [], 'qa  Paracraft'],
    ['minimap', [click(2321, 502), click(2397, 502)], ['/2\\s*[×x]/i']],
  ],
  catalog: [
    ['build', [click(1629, 1443)], ['Search by block ID or name', 'Edit mode']],
    ['movie-palette', [click(2200, 444)], ['Search by block ID or name']],
    ['code-palette', [click(2330, 444)], ['Search by block ID or name']],
    ['bag', [click(2460, 444)], []],
    ['logic-palette', [click(2065, 504)], ['Search by block ID or name']],
    ['decor-palette', [click(2200, 504)], ['Search by block ID or name']],
    ['tools-palette', [click(2330, 504)], ['Search by block ID or name']],
    ['templates', [click(2460, 504)], ['Local templates']],
    ['build-hotbar', [click(2067, 444), click(2220, 597)], ['Search by block ID or name']],
    ['place-block', [click(2499, 285), right(1080, 1040)], [], 'qa  Paracraft'],
  ],
  settings: [
    ['world-menu', [key('Escape')], ['World Menu', 'Save World', 'Settings']],
    ['display', [click(1040, 898)], ['UI Theme', 'Window Resolution']],
    ['audio', [click(755, 473)], ['Enable Game Audio', 'Master Volume']],
    ['controls', [click(820, 550)], ['Mouse and Touch Controls', 'Keyboard Shortcuts']],
    ['advanced', [click(840, 628)], ['Storage, Memory, and Diagnostics', 'Auto-Backup Folder']],
    ['environment', [click(1583, 1274), click(1629, 1443), click(2174, 294)], ['Sky and Weather', 'Nature Guide']],
  ],
  persistence: [
    ['save-dialog', [key('Escape'), click(1060, 711)], ['Save World', 'Save Locally']],
    ['save-result', [click(1500, 1058)], ['Local save successful']],
    ['exit-dialog', [key('Escape'), click(1470, 992)], ['local version 2', 'Restart the world']],
    ['home-return', [click(1710, 1055)], ['Create Offline'], 'FrontPageStage'],
    ['saved-card', [click(1380, 1052)], ['Local Worlds', '/^qa$/i']],
    ['reopened', [click(2050, 800)], [], 'qa  Paracraft'],
  ],
};

// Bound the number of native input and observation calls per CUA invocation.
export const replay = Object.entries(batches).flatMap(([batch, cases]) => {
  const slices = [];
  let calls = 0;
  let ids = [];
  for (const [id, actions] of cases) {
    const cost = actions.length + 1;
    if (calls + cost > 6) {
      slices.push([batch, ids]);
      calls = 0;
      ids = [];
    }
    calls += cost;
    ids.push(id);
  }
  if (ids.length) slices.push([batch, ids]);
  return slices;
});

export function createSmoke(app, runDir) {
  const directory = join(runDir, 'screens');
  const observation = async (mode = 'combined') => {
    if (mode === 'separate') {
      const state = await app.getAXState({ emit: false, disableDiffing: true });
      return { state, screenshot: await app.getScreenshot({ emit: false }) };
    }
    return app.getAXStateAndScreenshot({ emit: false, disableDiffing: true });
  };

  return {
    async run(batch, ids) {
      const plan = batches[batch];
      if (!plan || !ids?.length || new Set(ids).size !== ids.length ||
          ids.some(id => !plan.some(row => row[0] === id))) {
        throw new Error('Specify a known batch and unique checkpoint IDs.');
      }
      const results = [];
      for (const [id, actions, expectedText, expectedWindow] of plan.filter(row => ids.includes(row[0]))) {
        const startedAt = performance.now();
        let state = '';
        let error = '';
        await mkdir(directory, { recursive: true });
        try {
          for (const [method, target, options] of actions) await app[method](target, options);
          const result = await observation();
          state = result.state;
          const bytes = Buffer.from(result.screenshot);
          await writeFile(join(directory, id + '.capture'), bytes);
          const [width, height] = screenshotDimensions(bytes);
          if (width !== 2560 || height !== 1504) {
            throw new Error('Expected a 2560 × 1504 capture. Inspect the window before replaying coordinates.');
          }
          if (expectedWindow && !state.includes(expectedWindow)) {
            throw new Error('Expected window to contain ' + expectedWindow);
          }
        } catch (failure) {
          error = String(failure);
        }
        const record = {
          batch, id, actions: actions.length, window: state.split('\n')[0], expectedText,
          expectedWindow, seconds: (performance.now() - startedAt) / 1000, error,
        };
        await writeFile(join(directory, id + '.json'), JSON.stringify(record));
        results.push(record);
        if (error) throw new Error(id + ' — ' + error);
      }
      return results.map(({ id, seconds }) => ({ id, seconds }));
    },

    async benchmark(order) {
      const samples = [];
      for (const mode of order) {
        if (!['combined', 'separate'].includes(mode)) throw new Error('Unknown capture mode');
        const start = performance.now();
        const { state, screenshot } = await observation(mode);
        if (!state || !screenshot?.length) throw new Error('Incomplete observation');
        samples.push({ mode, seconds: (performance.now() - start) / 1000 });
      }
      const file = join(runDir, 'benchmark.json');
      const previous = await readFile(file, 'utf8').then(JSON.parse, error => {
        if (error.code === 'ENOENT') return [];
        throw error;
      });
      await writeFile(file, JSON.stringify([...previous, ...samples], null, 2));
      return samples;
    },
  };
}

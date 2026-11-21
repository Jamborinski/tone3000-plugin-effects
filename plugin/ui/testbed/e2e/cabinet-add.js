// Cabinet add-path e2e: drives the REAL add path in the running testbed —
// palette add -> strip sync -> face render — for the new IR Cabinet block,
// and asserts the strip shows the cabinet face (Blend + per-slot Gain/Inv
// knobs) without dying. Mirrors wave-volume-add.js.
//
// Run:  xvfb-run -a node plugin/ui/testbed/e2e/cabinet-add.js

'use strict';

const path = require('path');
const os = require('os');
const fs = require('fs');
const { launchApp, setView, screenshot } = require('./e2e');

const OUT = path.join(os.tmpdir(), 't3k-e2e');
fs.mkdirSync(OUT, { recursive: true });

let passed = 0;
let failed = 0;
function check(name, cond, detail) {
  if (cond) {
    ++passed;
    console.log(`ok   ${name}`);
  } else {
    ++failed;
    console.log(`FAIL ${name}: ${detail}`);
  }
}

(async () => {
  const app = await launchApp('node-knob-change');
  try {
    await setView(app, true);
    await new Promise((r) => setTimeout(r, 300));

    const r = await app.sendCommand({
      type: 'node-add',
      args: { kind: 'cabinet', index: 2 },
    });
    const { id, labels, state } = { id: r.id, labels: r.labels, state: r.state };

    check('cabinet: add returned a block id', !!id, JSON.stringify(r));
    check('cabinet: strip visible after add', state !== 'no-strip', state);
    // Full cabinet face = Blend, Gain A, Gain B, Inv A, Inv B.
    check('cabinet: face shows Blend', labels.includes('Blend'), `labels=${labels}`);
    check('cabinet: face shows Gain A + Gain B',
          labels.includes('Gain A') && labels.includes('Gain B'), `labels=${labels}`);
    check('cabinet: face shows Inv A + Inv B',
          labels.includes('Inv A') && labels.includes('Inv B'), `labels=${labels}`);

    // The lane must now carry a cabinet block.
    const g = await app.sendCommand({ type: 'node-geometry', args: {} });
    check('app alive after cabinet add', !!g.lane, JSON.stringify(g));
    check('lane carries cabinet', g.lane.split(',').includes('cabinet'), `lane=${g.lane}`);

    await screenshot(app, path.join(OUT, 'cabinet-strip-face.png'));
    console.log(`\nscreenshot: ${path.join(OUT, 'cabinet-strip-face.png')}`);
  } finally {
    try { app.kill(); } catch { /* quit can race exit */ }
  }
  console.log(`\ncabinet e2e: ${passed} passed, ${failed} failed`);
  process.exit(failed === 0 ? 0 : 1);
})().catch((e) => {
  console.error('cabinet e2e crashed:', e);
  process.exit(2);
});

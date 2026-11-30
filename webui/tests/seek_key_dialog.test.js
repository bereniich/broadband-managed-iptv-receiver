// TST-413 (REQ-39, REQ-40; cases 1 – 10 of specification 1.7) and TST-415 (REQ-46 – REQ-48). Expected
// values from Sections 2.3.8, 2.3.9, 4.4.2 (seek base), 4.4.3, 4.4.4, 4.4.5 and the keys of Section 5.2.2.
import { test } from 'node:test';
import assert from 'node:assert/strict';
import { Context, Text, nowSeconds, statusMessage } from '../js/model.js';
import { createFixture, sessionState, T0 } from './fixture.js';

const K3 = '3A7F1C9E5B2D8046A1E3C5079B4D6F28';

function plays(fx) {
  return fx.mwc.callsOf('play').map((c) => c.params);
}

// Answers the pending play as session `n` and sends playing; in ARCHIVE the first picture is now.
async function playingAt(fx, n) {
  const { params } = fx.mwc.pendingCall('play');
  await fx.answerPlay(n);
  await fx.emit('session_state', sessionState(n, params.service_id, 'playing', {
    start: params.start, start_time: params.start === 'live' ? nowSeconds(fx.clock.now()) : params.start,
  }));
  fx.model.update({ firstPictureAt: fx.clock.now() });           // `playing` event of the <video> element
}

test('TST-413 seek steps accumulate into one play; forward to live; B only in ARCHIVE', async () => {
  const t = T0;
  const fx = createFixture({ nowS: t });
  await fx.start();
  await playingAt(fx, 1);                                        // LIVE svc-1
  let n = plays(fx).length;

  fx.press('LEFT');                                              // step 1: base 0 (live), +30, +30
  await fx.advance(100);
  fx.press('LEFT');
  assert.equal(fx.state.seekDistance, 60);
  await fx.advance(499);
  assert.equal(plays(fx).length, n);
  await fx.advance(1);
  assert.deepEqual(plays(fx).slice(n), [{ service_id: 'svc-1', start: t - 60 }]);   // floor(t + 0.6) − 60
  n = plays(fx).length;

  await playingAt(fx, 2);                                        // step 2: ARCHIVE at t − 60, base 60
  fx.press('RIGHT', 'RIGHT', 'RIGHT');
  await fx.advance(500);
  assert.deepEqual(plays(fx).slice(n), [{ service_id: 'svc-1', start: 'live' }]);   // distance −30 ≤ 0
  n = plays(fx).length;

  await playingAt(fx, 3);                                        // step 3: LIVE, →
  fx.press('RIGHT');
  assert.equal(fx.state.seekDistance, null);
  await fx.advance(1000);
  assert.equal(plays(fx).length, n);

  fx.press('LEFT', 'RIGHT');                                     // step 4: distance 0
  await fx.advance(500);
  assert.deepEqual(plays(fx).slice(n), [{ service_id: 'svc-1', start: 'live' }]);
  await playingAt(fx, 4);
  n = plays(fx).length;

  fx.app.session.play('svc-1', nowSeconds(fx.clock.now()) - 600);   // step 5: ARCHIVE, B
  await playingAt(fx, 5);
  n = plays(fx).length;
  fx.press('B');
  assert.deepEqual(plays(fx).slice(n), [{ service_id: 'svc-1', start: 'live' }]);
  n = plays(fx).length;

  await playingAt(fx, 6);                                        // step 6: LIVE, B
  fx.press('B');
  await fx.advance(1000);
  assert.equal(plays(fx).length, n);
});

test('TST-413 step 7: the base of a session restarted by set_key is the starting of the restart', async () => {
  const t = T0;
  const T = t - 600;
  const fx = createFixture({ nowS: t });
  await fx.start();
  await fx.answerPlay(1, { playing: true });
  fx.app.session.play('svc-3', T);                               // ARCHIVE session of T = t − 600
  await fx.answerPlay(2);
  await fx.emit('session_state', sessionState(2, 'svc-3', 'starting', { start: T }));   // at t
  await fx.emit('session_state', sessionState(2, 'svc-3', 'key_required', { reason: 'no_key', start: T, protected: true }));
  await fx.advance(60_000);
  fx.press(...K3, 'ENTER');                                      // restart by set_key (T-24)
  await fx.respond('set_key', {});
  await fx.emit('session_state', sessionState(2, 'svc-3', 'starting', { start: T }));   // at t + 60
  const n = plays(fx).length;
  await fx.advance(10_000);
  fx.press('LEFT');                                              // at t + 70: base floor(660) + 30 = 690
  await fx.advance(500);
  assert.deepEqual(plays(fx).slice(n), [{ service_id: 'svc-3', start: T - 20 }]);   // floor(t + 70.5) − 690
});

test('TST-413 step 8: before its starting, the base is the distance of the play just sent', async () => {
  const t = T0;
  const fx = createFixture({ nowS: t });
  await fx.start();
  await fx.answerPlay(1, { playing: true });
  fx.app.session.play('svc-1', t - 300);                         // play at t, no response, no starting yet
  const n = plays(fx).length;
  await fx.advance(100);
  fx.press('LEFT');                                              // at t + 0.1: base 300, +30
  assert.equal(fx.state.seekDistance, 330);
  await fx.advance(500);
  assert.deepEqual(plays(fx).slice(n), [{ service_id: 'svc-1', start: t - 330 }]);
});

test('TST-413 step 9: the base of the own play uses the clamped start point of session_state.start (REQ-41)', async () => {
  const t = T0;
  const fx = createFixture({ nowS: t });
  await fx.start();
  await fx.answerPlay(1, { playing: true });
  fx.app.session.play('svc-1', t - 8000);                        // the AL clamps it to t − 7195
  await fx.answerPlay(2);
  await fx.emit('session_state', sessionState(2, 'svc-1', 'starting', { start: t - 7195 }));   // at t
  const n = plays(fx).length;
  fx.press('RIGHT');                                             // ARCHIVE: base 7195, −30
  await fx.advance(500);
  assert.deepEqual(plays(fx).slice(n), [{ service_id: 'svc-1', start: t - 7165 }]);
});

test('TST-413 step 10: the base of the own play is playAt − start, not the arrival time of starting', async () => {
  const t = T0;
  const fx = createFixture({ nowS: t });
  await fx.start();
  await fx.answerPlay(1, { playing: true });
  await fx.advance(900);
  fx.app.session.play('svc-1', t - 60);                          // play at t + 0.9: playAt = t, distance 60
  await fx.answerPlay(2);
  await fx.advance(200);
  await fx.emit('session_state', sessionState(2, 'svc-1', 'starting', { start: t - 60 }));   // at t + 1.1
  const n = plays(fx).length;
  fx.press('RIGHT', 'RIGHT');                                    // base 60 (not floor(61.1)), −30, −30
  await fx.advance(500);
  assert.deepEqual(plays(fx).slice(n), [{ service_id: 'svc-1', start: 'live' }]);
});

test('TST-413 seek base of an adopted session (Section 4.4.4): playing_since, or now() before playing', async () => {
  const t = T0;
  const fx = createFixture({ nowS: t });
  await fx.start({
    status: sessionState(5, 'svc-2', 'key_required', { reason: 'no_key', start: t - 600, protected: true }),
  });
  assert.equal(fx.state.startingAt, t * 1000);                   // not played yet: now()
  fx.press('ESC');                                               // close the key dialog
  const n = plays(fx).length;
  fx.press('LEFT');                                              // base floor(t − (t − 600)) = 600, +30
  assert.equal(fx.state.seekDistance, 630);
  await fx.advance(500);
  assert.deepEqual(plays(fx).slice(n), [{ service_id: 'svc-2', start: t - 630 }]);
});

test('TST-413 seek base of an adopted session restarted by set_key (Section 4.4.4)', async () => {
  const t = T0;
  const fx = createFixture({ nowS: t });
  await fx.start({
    status: sessionState(5, 'svc-3', 'key_required', { reason: 'no_key', start: t - 600, protected: true }),
  });
  await fx.advance(30_000);
  fx.press(...K3, 'ENTER');                                      // restart by set_key (T-24)
  await fx.respond('set_key', {});
  await fx.emit('session_state', sessionState(5, 'svc-3', 'starting', { start: t - 600 }));   // at t + 30
  assert.equal(fx.state.startingAt, (t + 30) * 1000);            // the first starting after the adoption is a restart
  const n = plays(fx).length;
  await fx.advance(10_000);
  fx.press('LEFT');                                              // at t + 40: base floor(t + 30 − (t − 600)) = 630, +30
  await fx.advance(500);
  assert.deepEqual(plays(fx).slice(n), [{ service_id: 'svc-3', start: t - 620 }]);   // floor(t + 40.5) − 660
});

test('TST-415 key dialog: automatic opening, hexadecimal input, ENTER only with 32, rejected key, ESC, K', async () => {
  const fx = createFixture();
  await fx.start();
  await fx.answerPlay(6, { playing: true });
  fx.app.session.play('svc-3', 'live');
  await fx.answerPlay(7);
  fx.press('UP', 'LEFT', 'E');                                   // zap and seek running, context EPG
  assert.equal(fx.state.context, Context.EPG);
  const n = plays(fx).length;

  await fx.emit('session_state', sessionState(7, 'svc-3', 'key_required', { reason: 'no_key', protected: true }));
  assert.equal(fx.state.context, Context.KEY_DIALOG);            // step 1
  assert.equal(fx.state.keyDialogTitle, Text.ENTER_KEY);
  assert.equal(fx.state.seekDistance, null);
  assert.equal(fx.state.zapTarget, null);
  await fx.advance(1000);
  assert.equal(plays(fx).length, n, 'zap and seek timers cancelled');

  fx.press(...K3.slice(0, 7), 'G', 'L', ...K3.slice(7), '5');    // step 2: K3 contains E and B
  assert.equal(fx.state.keyBuffer, K3);
  assert.equal(fx.state.keyBuffer.length, 32);
  assert.equal(fx.state.context, Context.KEY_DIALOG, 'E and B are key characters, no shortcut');
  assert.equal(plays(fx).length, n);

  fx.press('BACKSPACE', 'ENTER');                                // step 3
  assert.equal(fx.state.keyBuffer.length, 31);
  assert.equal(fx.state.context, Context.KEY_DIALOG);
  assert.equal(fx.mwc.callsOf('set_key').length, 0);
  fx.press('8', 'ENTER');
  assert.deepEqual(fx.mwc.callsOf('set_key').map((c) => c.params), [{ service_id: 'svc-3', key: K3 }]);
  assert.equal(fx.state.context, Context.PLAYBACK);
  assert.equal(fx.state.keyBuffer, '');
  await fx.respond('set_key', {});

  await fx.emit('session_state', sessionState(7, 'svc-3', 'starting'));   // step 4
  await fx.emit('session_state', sessionState(7, 'svc-3', 'key_required', { reason: 'key_rejected', protected: true }));
  assert.equal(fx.state.context, Context.KEY_DIALOG);
  assert.equal(fx.state.keyDialogTitle, Text.INCORRECT_KEY);
  fx.press('ESC');
  assert.equal(fx.state.context, Context.PLAYBACK);
  assert.equal(statusMessage(fx.state), Text.PRESS_K);

  fx.press('K');                                                 // step 5
  assert.equal(fx.state.context, Context.KEY_DIALOG);
  assert.equal(fx.state.keyDialogTitle, Text.ENTER_KEY);
});

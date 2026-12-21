'use strict';

const assert = require('node:assert/strict');
const {beforeEach, test} = require('node:test');

const {setBackend} = require('../.test-dist/platform/backend-registry.js');

let invoked;
let listVisible;
let currentInput;
let nextError;

function record(name, result) {
  return (...args) => {
    invoked.push([name, ...args]);
    if (nextError) {
      const error = nextError;
      nextError = undefined;
      throw error;
    }
    return result;
  };
}

setBackend({
  ffplayShowChapters: record('ffplayShowChapters'),
  ffplayShowFiles: record('ffplayShowFiles'),
  ffplayHideList: record('ffplayHideList'),
  ffplayMoveList: record('ffplayMoveList'),
  ffplayChooseListItem: record('ffplayChooseListItem'),
  ffplaySearchList: record('ffplaySearchList'),
  ffplayTapList: record('ffplayTapList'),
  ffplayIsListVisible: () => listVisible,
  ffplayGetCurrentInput: () => currentInput,
});

const {FFplaySession} = require('../.test-dist/session.js');

beforeEach(() => {
  invoked = [];
  listVisible = false;
  currentInput = '';
  nextError = undefined;
});

test('list commands pass the session id and arguments to the backend', async () => {
  const session = new FFplaySession(7, 'ffplay -i movie.mkv');

  await session.showChapters();
  await session.showFiles('/media/shows');
  await session.hideList();
  await session.moveList(-2);
  await session.chooseListItem();
  await session.searchList('pilot');
  await session.tapList(120, 45);

  assert.deepEqual(invoked, [
    ['ffplayShowChapters', 7],
    ['ffplayShowFiles', 7, '/media/shows'],
    ['ffplayHideList', 7],
    ['ffplayMoveList', 7, -2],
    ['ffplayChooseListItem', 7],
    ['ffplaySearchList', 7, 'pilot'],
    ['ffplayTapList', 7, 120, 45],
  ]);
});

test('showFiles without a directory asks the backend for the media directory', async () => {
  const session = new FFplaySession(8, 'ffplay -i movie.mkv');

  await session.showFiles();

  assert.deepEqual(invoked, [['ffplayShowFiles', 8, '']]);
});

test('list visibility is reported as a boolean', () => {
  const session = new FFplaySession(9, 'ffplay -i movie.mkv');

  assert.equal(session.isListVisible(), false);
  listVisible = true;
  assert.equal(session.isListVisible(), true);
});

test('current input is null until the backend reports a name', () => {
  const session = new FFplaySession(10, 'ffplay -i movie.mkv');

  assert.equal(session.getCurrentInput(), null);
  currentInput = 'chapter-02.mkv';
  assert.equal(session.getCurrentInput(), 'chapter-02.mkv');
});

test('a failed list command rejects with the native error', async () => {
  const session = new FFplaySession(11, 'ffplay -i movie.mkv');
  nextError = new Error('ffplay_kit_session_list_tap failed with code -38.');

  await assert.rejects(session.tapList(1, 2), /failed with code -38/);
});

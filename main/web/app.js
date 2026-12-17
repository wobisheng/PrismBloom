'use strict';

const WIDTH = 24,
  HEIGHT = 16,
  CELL = 20,
  PALETTE = 16,
  COLOR_BYTES = PALETTE * 3;
const SIZE = COLOR_BYTES + WIDTH * HEIGHT;
const PLANT_SLOT = 3,
  BIRD_SLOT = 4,
  SIGN_SLOT = 5;
const spriteObjects = [
  { scene: 0, target: 1, name: '鱼 1', guide: '鱼头朝右' },
  { scene: 0, target: 2, name: '鱼 2', guide: '鱼头朝右' },
  { scene: 0, target: 3, name: '鱼 3', guide: '鱼头朝右' },
  { scene: 0, target: 4, name: '水草', guide: '根部朝下' },
  { scene: 1, target: 5, name: '鸟儿', guide: '鸟头朝右' },
  { scene: 3, target: 6, name: '楼顶招牌', guide: '招牌横向绘制' },
  { scene: 0, target: 7, name: '螃蟹', guide: '身体居中' },
  { scene: 8, target: 10, name: '水母伞盖', guide: '触须由场景绘制' },
  { scene: 9, target: 11, name: '列车车身', guide: '车头朝右' },
  { scene: 10, target: 12, name: '帆船', guide: '船身在下，船帆在上' },
  { scene: 11, target: 13, name: '叶片', guide: '主体居中' },
  { scene: 12, target: 14, name: '飞船', guide: '船头朝右' },
  { scene: 2, target: 15, name: '风筝', guide: '起风放风筝时显示' },
  { scene: 4, target: 16, name: '孔明灯灯罩', guide: '用亮色绘制灯罩' },
  { scene: 6, target: 17, name: '烟花绽放图案', guide: '绽放图案以画布中央为中心' },
  { scene: 7, target: 18, name: '雪山轮廓', guide: '打开雪山时显示' },
];
const colors = [
  '#000000',
  '#101c2a',
  '#f4fff5',
  '#55e6c1',
  '#2093af',
  '#4b62ff',
  '#ad82ff',
  '#ec68af',
  '#ea493b',
  '#fc914b',
  '#ffe568',
  '#98e55d',
  '#237b5c',
  '#9d4c73',
  '#a8c6cf',
  '#46596a',
];
const $ = (id) => document.getElementById(id);
const canvas = $('editor'),
  ctx = canvas.getContext('2d');
const legacyNames = ['fish', 'bubbles', 'plants', 'brightness', 'current', 'rotate', 'mirror'];
const skyNames = [...legacyNames, 'scene', 'sky'];
const landscapeNames = [...skyNames, 'mountains', 'grass'];
const names = [...landscapeNames, 'city'];
const skyScenes = [1, 2, 3, 9, 10, 11];
const birdExample = [
  '.......7..............',
  '......77..............',
  '.....766.......2......',
  '....7666......223.....',
  '...766666...223399....',
  '..76666662222339399...',
  '.7666666222222333aa...',
  '...66662222a333399....',
  '.....6222aa333399.....',
  '......622233399.......',
  '.....22333a99.........',
  '....223aa99...........',
];
const signExample = [
  '......................',
  '..666666666666666666..',
  '.6..................6.',
  '.6..777....77...777.6.',
  '.6..7..7..7..7..7...6.',
  '.6..777...7..7..777.6.',
  '.6..7..7..7..7..7...6.',
  '.6..7..7...77...777.6.',
  '.6..................6.',
  '..666666666666666666..',
];
const deviceButtons = ['feed-map', 'burst', 'save-settings', 'calibrate'];
const playButtons = [
  'toy-map',
  'route-bird',
  'route-send',
  'meteor-button',
  'gust-button',
  'firefly-button',
  'red-light',
  'green-light',
  'paint-sign',
  'lantern-color',
  'lantern-map',
];
const fireworksInputs = [
  'fireworks-kind',
  'fireworks-palette',
  'fireworks-count',
  'fireworks-size',
  'fireworks-interval',
  'fireworks-color',
];
const communityFields = ['community-visible', 'community-fetch', 'community-plants'];
const drafts = new Map(),
  saved = Array(spriteObjects.length).fill(false),
  objectChoices = new Map();
const changedSettings = new Set();
let viewType = null,
  uploading = false,
  converting = false;
let supportsSky = false,
  supportsLandscape = false,
  supportsCity = false,
  supportsLanterns = false,
  supportsPlay = false;
let supportsRain = false,
  supportsStudio = false,
  supportsFireworks = false;
let supportsNewScenes = false,
  supportsScenery = false,
  supportsStaticSprites = false,
  landscapeState;
let supportsLandscapeSunset = false;
let supportsClouds = false,
  cloudsHidden = 0,
  updatingClouds = false;
let supportsDayCycle = false,
  dayCycle = 0,
  updatingDayCycle = false;
let supportsCommunity = false,
  supportsCommunityOptions = false;
let pendingCommunity = Promise.resolve(),
  communityWrites = 0;
let supportsDisplayOffset = false,
  savedDisplayOffset = 26,
  displayOffsetTimer,
  displayOffsetWrites = 0;
let pendingDisplayOffset = Promise.resolve();
let slot = 0,
  selected = 3,
  erasing = false,
  drawing = null,
  online = false,
  loading = false;
let revision = 0,
  toastTimer,
  settingsTimer;
let pendingSettings = Promise.resolve();
let fireworksTimer,
  fireworksDirty = false,
  pendingFireworks = Promise.resolve();
let objectOptions = '',
  editorReadMode;

function fromHex(hex) {
  return [1, 3, 5].map((i) => parseInt(hex.slice(i, i + 2), 16));
}

function emptySprite() {
  const bytes = new Uint8Array(SIZE);
  colors.forEach((value, i) => bytes.set(fromHex(value), i * 3));
  return bytes;
}

function occupiedBounds(rgba, width, height) {
  let left = width,
    top = height,
    right = -1,
    bottom = -1;
  for (let y = 0, index = 3; y < height; y++) {
    for (let x = 0; x < width; x++, index += 4) {
      if (rgba[index] < 128) continue;
      left = Math.min(left, x);
      top = Math.min(top, y);
      right = Math.max(right, x);
      bottom = y;
    }
  }
  if (right < 0) throw new Error('PNG 没有可见像素');
  return { x: left, y: top, width: right - left + 1, height: bottom - top + 1 };
}

function colorBox(samples) {
  const { min, max, weight } = samples.reduce(
    (box, { rgb, count }) => {
      for (let i = 0; i < 3; i++) {
        box.min[i] = Math.min(box.min[i], rgb[i]);
        box.max[i] = Math.max(box.max[i], rgb[i]);
      }
      box.weight += count;
      return box;
    },
    { min: [255, 255, 255], max: [0, 0, 0], weight: 0 },
  );
  const ranges = max.map((value, i) => value - min[i]);
  const range = Math.max(...ranges);
  return { samples, weight, axis: ranges.indexOf(range), score: range * weight };
}

function quantizeSprite(rgba) {
  const histogram = new Map(),
    pixels = [];
  for (let p = 0; p < SIZE - COLOR_BYTES; p++) {
    const start = p * 4;
    if (rgba[start + 3] < 128) continue;
    const rgb = Array.from(rgba.subarray(start, start + 3));
    const key = (rgb[0] << 16) | (rgb[1] << 8) | rgb[2];
    if (!histogram.has(key)) histogram.set(key, { rgb, count: 0 });
    const color = histogram.get(key);
    color.count++;
    pixels.push({ p, color });
  }
  if (!pixels.length) throw new Error('缩小后没有可见像素。可以裁剪原图再导入。');

  const boxes = [colorBox([...histogram.values()])];
  while (boxes.length < PALETTE - 1) {
    boxes.sort((a, b) => b.score - a.score);
    const box = boxes[0];
    if (!box.score) break;
    const ordered = box.samples.sort((a, b) => a.rgb[box.axis] - b.rgb[box.axis]);
    let split = 1,
      weight = ordered[0].count;
    while (split < ordered.length - 1 && weight < box.weight / 2) weight += ordered[split++].count;
    boxes.splice(0, 1, colorBox(ordered.slice(0, split)), colorBox(ordered.slice(split)));
  }

  const palette = boxes.map(({ samples, weight }) =>
    [0, 1, 2].map((channel) =>
      Math.round(samples.reduce((sum, { rgb, count }) => sum + rgb[channel] * count, 0) / weight),
    ),
  );
  const bytes = emptySprite();
  palette.forEach((rgb, i) => bytes.set(rgb, (i + 1) * 3));
  for (const { p, color } of pixels) {
    let nearest = 0,
      distance = Infinity;
    palette.forEach((rgb, i) => {
      const error =
        2 * (rgb[0] - color.rgb[0]) ** 2 + 3 * (rgb[1] - color.rgb[1]) ** 2 + (rgb[2] - color.rgb[2]) ** 2;
      if (error < distance) {
        nearest = i;
        distance = error;
      }
    });
    bytes[COLOR_BYTES + p] = nearest + 1;
  }
  return bytes;
}

async function importPng(file) {
  if (file.size > 8 * 1024 * 1024) throw new Error('请选择 8 MB 以内的 PNG');
  const header = new DataView(await file.slice(0, 24).arrayBuffer());
  if (
    header.byteLength < 24 ||
    header.getUint32(0) !== 0x89504e47 ||
    header.getUint32(4) !== 0x0d0a1a0a ||
    header.getUint32(8) !== 13 ||
    header.getUint32(12) !== 0x49484452
  ) {
    throw new Error('请选择有效的 PNG 图片');
  }
  const width = header.getUint32(16),
    height = header.getUint32(20);
  if (!width || !height || width > 4096 || height > 4096 || width * height > 4194304) {
    throw new Error('图片尺寸过大。单边最多 4096 像素，总计最多约 419 万像素。');
  }
  let bitmap;
  try {
    bitmap = await createImageBitmap(new Blob([file], { type: 'image/png' }));
  } catch {
    throw new Error('无法读取 PNG，请重新导出图片后再试');
  }
  const source = document.createElement('canvas'),
    sprite = document.createElement('canvas');
  try {
    source.width = bitmap.width;
    source.height = bitmap.height;
    const scan = source.getContext('2d', { willReadFrequently: true });
    scan.drawImage(bitmap, 0, 0);
    const crop = occupiedBounds(
      scan.getImageData(0, 0, bitmap.width, bitmap.height).data,
      bitmap.width,
      bitmap.height,
    );
    sprite.width = WIDTH;
    sprite.height = HEIGHT;
    const target = sprite.getContext('2d', { willReadFrequently: true });
    const scale = Math.min(WIDTH / crop.width, HEIGHT / crop.height);
    const drawWidth = Math.max(1, Math.round(crop.width * scale));
    const drawHeight = Math.max(1, Math.round(crop.height * scale));
    target.imageSmoothingEnabled = scale < 1;
    target.imageSmoothingQuality = 'high';
    target.drawImage(
      bitmap,
      crop.x,
      crop.y,
      crop.width,
      crop.height,
      Math.floor((WIDTH - drawWidth) / 2),
      Math.floor((HEIGHT - drawHeight) / 2),
      drawWidth,
      drawHeight,
    );
    return quantizeSprite(target.getImageData(0, 0, WIDTH, HEIGHT).data);
  } finally {
    bitmap.close();
    source.width = 0;
  }
}

function spriteColor(bytes, i) {
  return '#' + Array.from(bytes.subarray(i * 3, i * 3 + 3), (n) => n.toString(16).padStart(2, '0')).join('');
}

function draft() {
  return drafts.get(slot);
}
function spritePath(index) {
  if (index === SIGN_SLOT) return '/api/sign';
  if (index === BIRD_SLOT) return '/api/bird';
  return index === PLANT_SLOT ? '/api/plant' : `/api/fish/${index}`;
}

async function requestObject(target, raw) {
  const packet = raw ? Uint8Array.of(11, target, ...raw) : Uint8Array.of(10, target);
  const response = await request('/api/studio', 'POST', packet);
  const data = new Uint8Array(await response.arrayBuffer());
  if (data.length !== (raw ? 1 : 1 + SIZE) || data[0] !== 0) throw new Error('贴图读写失败');
  return data.subarray(1);
}

function notice(text, error = false) {
  const toast = $('status');
  toast.textContent = text;
  toast.classList.toggle('error', error);
  toast.hidden = false;
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => {
    toast.hidden = true;
  }, 3300);
}

async function request(path, method = 'GET', body, timeout = 12000) {
  const response = await fetch(path, {
    method,
    headers: body ? { 'Content-Type': 'application/octet-stream' } : {},
    body,
    signal: AbortSignal.timeout(timeout),
  });
  if (!response.ok) {
    const error = new Error(`HTTP ${response.status}`);
    error.status = response.status;
    if (response.headers.get('Content-Type')?.includes('application/json')) {
      error.detail = (await response.json().catch(() => ({})))?.error;
    }
    throw error;
  }
  return response;
}

function paint() {
  const bytes = draft().bytes;
  for (let y = 0; y < HEIGHT; y++) {
    for (let x = 0; x < WIDTH; x++) {
      const index = bytes[COLOR_BYTES + y * WIDTH + x];
      ctx.fillStyle = index ? spriteColor(bytes, index) : (x + y) % 2 ? '#202e34' : '#172327';
      ctx.fillRect(x * CELL, y * CELL, CELL, CELL);
    }
  }
  ctx.beginPath();
  ctx.strokeStyle = '#09171860';
  for (let x = 1; x < WIDTH; x++) {
    ctx.moveTo(x * CELL + 0.5, 0);
    ctx.lineTo(x * CELL + 0.5, canvas.height);
  }
  for (let y = 1; y < HEIGHT; y++) {
    ctx.moveTo(0, y * CELL + 0.5);
    ctx.lineTo(canvas.width, y * CELL + 0.5);
  }
  ctx.stroke();
}

function refreshEditor() {
  const current = draft();
  const isPlant = slot === PLANT_SLOT;
  const object = spriteObjects[slot];
  $('editor-guide').textContent = `24 × 16 像素 · ${object.guide}`;
  $('sample').textContent = `示例${slot < PLANT_SLOT ? '鱼' : object.name}`;
  $('sample').hidden = slot > SIGN_SLOT;
  $('symmetry-label').textContent = isPlant ? '左右对称' : '上下对称';
  canvas.setAttribute('aria-label', `${object.name}像素画布，拖动绘画`);
  $('pen').setAttribute('aria-pressed', !erasing);
  $('eraser').setAttribute('aria-pressed', erasing);
  const editingBlocked = loading || converting;
  $('undo').disabled = editingBlocked || !current.history.length;
  $('color').disabled = editingBlocked || erasing;
  $('sample').disabled = $('clear').disabled = editingBlocked;
  $('png-import').disabled = editingBlocked || uploading;
  $('upload').disabled = !online || editingBlocked || uploading;
  $('sprite-object').disabled = Boolean(drawing) || converting;
  $('color').value = spriteColor(current.bytes, selected);
  for (const button of $('palette').children) {
    const colorIndex = Number(button.dataset.index);
    button.setAttribute('aria-pressed', colorIndex === (erasing ? 0 : selected));
    if (colorIndex) button.style.backgroundColor = spriteColor(current.bytes, colorIndex);
  }
  $('draft').textContent = converting
    ? '正在生成像素贴图…'
    : loading
      ? '正在读取贴图…'
      : current.dirty
        ? '有未保存的修改'
        : saved[slot]
          ? '已保存在设备中'
          : '空槽位';
  paint();
}

function remember() {
  const current = draft();
  current.history.push({ bytes: current.bytes.slice(), dirty: current.dirty });
  if (current.history.length > 32) current.history.shift();
}

function gridPoint(event) {
  const rect = canvas.getBoundingClientRect();
  return {
    x: Math.max(0, Math.min(WIDTH - 1, Math.floor(((event.clientX - rect.left) * WIDTH) / rect.width))),
    y: Math.max(0, Math.min(HEIGHT - 1, Math.floor(((event.clientY - rect.top) * HEIGHT) / rect.height))),
  };
}

function stroke(from, to) {
  const bytes = draft().bytes,
    index = erasing ? 0 : selected,
    mirror = $('symmetry').checked;
  let { x, y } = from;
  const dx = Math.abs(to.x - x),
    sx = x < to.x ? 1 : -1;
  const dy = -Math.abs(to.y - y),
    sy = y < to.y ? 1 : -1;
  let error = dx + dy;
  for (;;) {
    bytes[COLOR_BYTES + y * WIDTH + x] = index;
    if (mirror) {
      const mirrored = slot === PLANT_SLOT ? y * WIDTH + WIDTH - 1 - x : (HEIGHT - 1 - y) * WIDTH + x;
      bytes[COLOR_BYTES + mirrored] = index;
    }
    if (x === to.x && y === to.y) break;
    const doubled = 2 * error;
    if (doubled >= dy) {
      error += dy;
      x += sx;
    }
    if (doubled <= dx) {
      error += dx;
      y += sy;
    }
  }
  draft().dirty = true;
  refreshEditor();
}

canvas.addEventListener('pointerdown', (event) => {
  if (loading || converting || drawing || event.button !== 0) return;
  canvas.setPointerCapture(event.pointerId);
  remember();
  drawing = { id: event.pointerId, point: gridPoint(event) };
  stroke(drawing.point, drawing.point);
});
canvas.addEventListener('pointermove', (event) => {
  if (event.pointerId !== drawing?.id) return;
  const next = gridPoint(event);
  if (next.x !== drawing.point.x || next.y !== drawing.point.y) stroke(drawing.point, next);
  drawing.point = next;
});
for (const name of ['pointerup', 'pointercancel', 'lostpointercapture']) {
  canvas.addEventListener(name, (event) => {
    if (event.pointerId !== drawing?.id) return;
    drawing = null;
    syncSpriteEditor(Number($('scene').value));
    refreshEditor();
  });
}

$('pen').onclick = () => {
  erasing = false;
  refreshEditor();
};
$('eraser').onclick = () => {
  erasing = true;
  refreshEditor();
};
$('color').onchange = () => {
  remember();
  draft().bytes.set(fromHex($('color').value), selected * 3);
  draft().dirty = true;
  refreshEditor();
};
$('undo').onclick = () => {
  const current = draft();
  Object.assign(current, current.history.pop());
  refreshEditor();
};
$('clear').onclick = () => {
  remember();
  draft().bytes.fill(0, COLOR_BYTES);
  draft().dirty = true;
  refreshEditor();
};
$('png-import').onclick = () => $('png-file').click();
$('png-file').onchange = async (event) => {
  const file = event.target.files[0];
  event.target.value = '';
  if (!file || loading || converting || uploading || drawing) return;
  converting = true;
  refreshEditor();
  try {
    const bytes = await importPng(file);
    remember();
    draft().bytes = bytes;
    draft().dirty = true;
    selected = 1;
    erasing = false;
    notice('已转成像素贴图，可继续手绘或保存');
  } catch (error) {
    notice(error.message || 'PNG 导入失败', true);
  } finally {
    converting = false;
    syncSpriteEditor(Number($('scene').value));
    refreshEditor();
  }
};
$('sample').onclick = () => {
  remember();
  const current = draft(),
    pixels = current.bytes.subarray(COLOR_BYTES);
  pixels.fill(0);
  const plant = slot === PLANT_SLOT;
  const isBird = slot === BIRD_SLOT;
  const example =
    slot === SIGN_SLOT
      ? signExample
      : isBird
        ? birdExample
        : plant
          ? [
              '........b.............',
              '........b....b........',
              '.......3b...b3........',
              '......33c..b3.........',
              '...bb.3c..b3..........',
              '..b3b.3c.b3...bb......',
              '...b3b.c3c..bb3.......',
              '....b3bcc..bb3........',
              '.....b3cc.bb3.........',
              '......3ccbc3..........',
              '.......ccc3...........',
              '.......ccc............',
              '......ccccc...........',
              '.....cc.c.cc..........',
            ]
          : [
              '...........44........',
              '.4........434........',
              '.344....44333444.....',
              '..344444333333344....',
              '...4443333333332544..',
              '..34444334334333344..',
              '.344...4444444444....',
              '.4.......454.........',
            ];
  example.forEach((row, y) =>
    Array.from(row).forEach((value, x) => {
      if (value !== '.') pixels[(y + (plant || isBird ? 2 : 4)) * WIDTH + x + 1] = parseInt(value, 16);
    }),
  );
  current.dirty = true;
  refreshEditor();
};

async function selectSlot(index, refresh = false) {
  if (drawing || converting) return;
  const token = ++revision;
  slot = index;
  if (!drafts.has(index))
    drafts.set(index, { bytes: emptySprite(), history: [], dirty: false, loaded: false });
  const current = draft();
  loading = online && !current.dirty && (!current.loaded || refresh);
  refreshEditor();
  if (!loading) return;
  try {
    const bytes = supportsStaticSprites
      ? await requestObject(spriteObjects[index].target)
      : new Uint8Array(await (await request(spritePath(index))).arrayBuffer());
    if (bytes.length !== SIZE) throw new Error('Invalid sprite length');
    if (token !== revision) return;
    current.bytes = bytes;
    current.loaded = true;
    current.history = [];
    saved[index] = bytes.subarray(COLOR_BYTES).some(Boolean);
    if (!saved[index]) current.bytes = emptySprite();
  } catch (error) {
    if (token === revision) notice('读取贴图失败', true);
  } finally {
    if (token === revision) {
      loading = false;
      refreshEditor();
    }
  }
}

$('sprite-object').onchange = () => {
  const index = Number($('sprite-object').value);
  if (!spriteObjects[index]) return;
  objectChoices.set(spriteObjects[index].scene, index);
  selectSlot(index);
};
for (let index = 0; index < PALETTE; index++) {
  const button = document.createElement('button');
  button.type = 'button';
  button.dataset.index = index;
  button.setAttribute('aria-label', index ? `颜色 ${index}` : '透明');
  if (!index) button.className = 'transparent';
  button.onclick = () => {
    erasing = index === 0;
    if (index) selected = index;
    refreshEditor();
  };
  $('palette').append(button);
}

$('upload').onclick = async () => {
  const index = slot,
    current = draft(),
    snapshot = current.bytes.slice();
  uploading = true;
  refreshEditor();
  try {
    if (index === PLANT_SLOT) await sendSettings();
    if (supportsStaticSprites) await requestObject(spriteObjects[index].target, snapshot);
    else await request(spritePath(index), 'PUT', snapshot);
    current.dirty = snapshot.some((v, i) => v !== current.bytes[i]);
    saved[index] = snapshot.subarray(COLOR_BYTES).some(Boolean);
    current.loaded = true;
    if (index === PLANT_SLOT) {
      if (saved[index]) $('plants').value = '4';
      else if ($('plants').value === '4') $('plants').value = '3';
      notice(saved[index] ? '水草已放入鱼缸' : '已清除自绘水草');
    } else {
      const { name } = spriteObjects[index];
      notice(saved[index] ? `${name}贴图已保存` : `已恢复${name}的内置外观`);
    }
  } catch (error) {
    notice('保存失败，画稿仍在当前网页', true);
  } finally {
    uploading = false;
    refreshEditor();
  }
};

function syncSpriteEditor(scene) {
  const eligible = spriteObjects.flatMap((object, index) => {
    const legacy =
      index <= PLANT_SLOT || (index === BIRD_SLOT && supportsSky) || (index === SIGN_SLOT && supportsPlay);
    return object.scene === scene && (supportsStaticSprites || legacy) ? [index] : [];
  });
  $('scene-pixel-editor').hidden = !eligible.length;
  if (!eligible.length) return null;
  const signature = eligible.join(',');
  if (signature !== objectOptions) {
    $('sprite-object').replaceChildren(
      ...eligible.map((index) => new Option(spriteObjects[index].name, String(index))),
    );
    objectOptions = signature;
  }
  const chosen = objectChoices.get(scene);
  const index = eligible.includes(chosen) ? chosen : eligible[0];
  $('sprite-object').value = String(index);
  if (slot !== index) selectSlot(index);
  return index;
}

function refreshObjectEditor(target) {
  const index = spriteObjects.findIndex((object) => object.target === target);
  const current = drafts.get(index);
  if (!current) return;
  current.loaded = false;
  if (index === slot && online && !current.dirty && !$('scene-pixel-editor').hidden) selectSlot(index, true);
}

function syncClouds(scene = Number($('scene').value)) {
  const index = skyScenes.indexOf(scene);
  const available = supportsClouds && index !== -1;
  $('cloud-control').hidden = !available;
  $('clouds').disabled = !available || !online || updatingClouds;
  $('clouds').checked = !available || !(cloudsHidden & (1 << index));
  return available;
}

$('clouds').addEventListener('change', async () => {
  const scene = Number($('scene').value),
    index = skyScenes.indexOf(scene);
  if (index === -1 || $('clouds').disabled) return;
  const bit = 1 << index;
  const visible = $('clouds').checked;
  const previous = cloudsHidden;
  cloudsHidden = visible ? cloudsHidden & ~bit : cloudsHidden | bit;
  updatingClouds = true;
  syncClouds();
  try {
    await request('/api/clouds', 'PUT', Uint8Array.of(scene, Number(visible)));
  } catch {
    cloudsHidden = previous;
    notice('云朵设置保存失败', true);
  } finally {
    updatingClouds = false;
    syncClouds();
  }
});

$('day-cycle').addEventListener('change', async () => {
  const scene = Number($('scene').value),
    index = skyScenes.indexOf(scene);
  if (index === -1 || $('day-cycle').disabled) return;
  const bit = 1 << index,
    enabled = $('day-cycle').checked;
  const previous = dayCycle;
  dayCycle = enabled ? dayCycle | bit : dayCycle & ~bit;
  updatingDayCycle = true;
  syncLabels();
  try {
    await sendSettings();
    await window.prismLandscapes?.flush();
    await request('/api/day-cycle', 'PUT', Uint8Array.of(scene, Number(enabled)));
  } catch {
    dayCycle = previous;
    notice('一日渐变设置保存失败', true);
  } finally {
    updatingDayCycle = false;
    syncLabels();
  }
});

function updateCommunityStatus(state) {
  const count = state.community_count || 0;
  const playing = count ? ' · 已载入 ' + count + ' 条鱼图' : '';
  const text = {
    0: '等待设备同步公共鱼缸',
    1: '请插入 FAT32 TF 卡并重新上电',
    2: '等待开发板连接路由器' + playing,
    3: '设备正在校准网络时间' + playing,
    4: '正在读取鱼类列表并通过 SCDN 下载贴图' + playing,
    5: 'TF 卡已缓存 ' + count + ' 条公共鱼图',
    6: '使用 TF 卡缓存的 ' + count + ' 条鱼，设备会继续同步',
    7: '公共鱼缸同步未完成，稍后自动重试。串口 public_fish 日志会显示失败环节' + playing,
    8: '公共鱼缸暂无可显示的鱼',
    9: 'TF 卡缓存读写失败' + playing,
    upgrade: '请更新开发板固件以启用直连和 TF 卡缓存',
    waiting: '等待设备同步公共鱼缸',
    failed: '暂时连不上 Draw a Fish，稍后自动重试',
    cached: '暂时连不上 Draw a Fish，继续播放上次同步的鱼',
    empty: '公共鱼缸暂无可显示的鱼',
    ready: count ? '已同步 ' + count + ' 条公共鱼图，轮流播放' : '正在同步公共鱼缸',
  };
  $('community-status').textContent =
    text[state.community_status] || (count ? '设备已收到 ' + count + ' 条公共鱼图' : '等待设备同步公共鱼缸');
}

function syncCommunityLabels() {
  for (const id of communityFields.slice(0, 2)) $(id + '-value').value = $(id).value;
}

function loadCommunityOptions(state) {
  supportsCommunityOptions = Array.isArray(state.community_options) && state.community_options.length === 3;
  if (!supportsCommunityOptions || communityWrites) return;
  communityFields.forEach((id, i) => {
    if ($(id) !== document.activeElement) $(id).value = state.community_options[i];
  });
  syncCommunityLabels();
}

communityFields.forEach((id, index) => {
  $(id).addEventListener('input', syncCommunityLabels);
  $(id).addEventListener('change', () => {
    const packet = Uint8Array.of(index, Number($(id).value));
    ++communityWrites;
    pendingCommunity = pendingCommunity
      .then(() => request('/api/community', 'PUT', packet))
      .catch(() => notice('实时鱼缸设置保存失败', true))
      .finally(() => {
        --communityWrites;
      });
  });
});

const offsetSlider = $('display-offset'),
  offsetNumber = $('display-offset-number');

function syncDisplayOffset() {
  const value = Number(offsetSlider.value);
  $('display-offset-value').value = value
    ? `${value > 0 ? '上移' : '下移'} ${Math.abs(value)} 像素`
    : '居中 · 0 像素';
  $('display-offset-control').hidden = !supportsDisplayOffset;
  offsetSlider.disabled = offsetNumber.disabled = !supportsDisplayOffset || !online;
  const save = $('save-display-offset');
  save.disabled = offsetSlider.disabled || value === savedDisplayOffset;
  save.textContent = value === savedDisplayOffset ? '偏移已保存' : '保存偏移';
}

function loadDisplayOffset(state) {
  supportsDisplayOffset =
    Number.isInteger(state.display_offset) && Number.isInteger(state.display_offset_saved);
  if (supportsDisplayOffset && !displayOffsetTimer && !displayOffsetWrites) {
    savedDisplayOffset = state.display_offset_saved;
    if (document.activeElement !== offsetNumber && document.activeElement !== offsetSlider) {
      offsetSlider.value = offsetNumber.value = state.display_offset;
    }
  }
  syncDisplayOffset();
}

function sendDisplayOffset(save) {
  clearTimeout(displayOffsetTimer);
  displayOffsetTimer = undefined;
  const value = Number(offsetSlider.value);
  ++displayOffsetWrites;
  pendingDisplayOffset = pendingDisplayOffset
    .then(() => request('/api/display-offset', 'PUT', Uint8Array.of(Number(save), value & 255)))
    .then(() => {
      if (save) {
        savedDisplayOffset = value;
        notice('画面偏移已保存');
      }
    })
    .catch(() => notice(save ? '画面偏移保存失败' : '画面偏移预览失败', true))
    .finally(() => {
      --displayOffsetWrites;
      syncDisplayOffset();
    });
}

function previewDisplayOffset() {
  syncDisplayOffset();
  clearTimeout(displayOffsetTimer);
  displayOffsetTimer = setTimeout(() => sendDisplayOffset(false), 180);
}

offsetSlider.addEventListener('input', () => {
  offsetNumber.value = offsetSlider.value;
  previewDisplayOffset();
});
offsetNumber.addEventListener('input', () => {
  if (offsetNumber.value && offsetNumber.validity.valid) {
    offsetSlider.value = offsetNumber.value;
    syncDisplayOffset();
  }
});
offsetNumber.addEventListener('change', () => {
  if (Number.isFinite(offsetNumber.valueAsNumber))
    offsetSlider.value = Math.round(offsetNumber.valueAsNumber);
  offsetNumber.value = offsetSlider.value;
  previewDisplayOffset();
});
$('save-display-offset').onclick = () => sendDisplayOffset(true);

function syncLabels() {
  $('fish-value').value = $('fish').value;
  $('bubbles-value').value = `${$('bubbles').value}%`;
  $('brightness-value').value = `${$('brightness').value}%`;
  syncDisplayOffset();
  const sky = supportsSky && $('scene').value === '1';
  const grass = supportsLandscape && $('scene').value === '2';
  const city = supportsCity && $('scene').value === '3';
  const lanterns = supportsLanterns && $('scene').value === '4';
  const custom = supportsStudio && $('scene').value === '5';
  const fireworks = supportsFireworks && $('scene').value === '6';
  const scene = Number($('scene').value);
  const newScene = supportsNewScenes && scene >= 7 && scene <= 12;
  const community = supportsCommunity && scene === 13;
  const cycleIndex = skyScenes.indexOf(scene),
    canCycle = supportsDayCycle && cycleIndex !== -1;
  const cycling = canCycle && Boolean(dayCycle & (1 << cycleIndex));
  const mountains = sky && supportsLandscape && (cycling || $('sky').value === '1');
  $('day-cycle-control').hidden = !canCycle;
  $('day-cycle').checked = cycling;
  $('day-cycle').disabled = !canCycle || !online || updatingDayCycle;
  $('scene-controls').hidden = !supportsSky;
  $('scene-parameters-title').textContent =
    `${$('scene').selectedOptions[0]?.textContent || '鱼缸'} · 场景参数`;
  const clouds = syncClouds(scene);
  const landscapeTime = window.prismLandscapes?.update(newScene ? scene : 0, online, cycling);
  $('scene-appearance').hidden = !(sky || grass || city || clouds || landscapeTime || canCycle);
  syncSpriteEditor(scene);
  $('sky-control').hidden = !sky;
  $('grass-scene').hidden = $('sky-day').hidden = !supportsLandscape;
  $('grass-scene').disabled = $('sky-day').disabled = !supportsLandscape;
  $('grass-control').hidden = !grass;
  $('city-scene').hidden = $('city-scene').disabled = !supportsCity;
  $('lantern-scene').hidden = $('lantern-scene').disabled = !supportsLanterns;
  $('city-control').hidden = !city;
  $('custom-scene').hidden = !supportsStudio;
  $('custom-controls').hidden = !custom;
  $('community-scene').hidden = $('community-scene').disabled = !supportsCommunity;
  $('community-controls').hidden = !community;
  $('community-options').hidden = !supportsCommunityOptions;
  for (const id of communityFields) $(id).disabled = !community || !supportsCommunityOptions || !online;
  $('fireworks-scene').hidden = $('fireworks-scene').disabled = !supportsFireworks;
  for (const id of ['fireworks-prism-kind', 'fireworks-prism-color'])
    $(id).hidden = $(id).disabled = !supportsScenery;
  for (const id of ['sky-rain', 'grass-rain', 'city-rain']) $(id).hidden = $(id).disabled = !supportsRain;
  for (const id of ['grass-dawn', 'city-night']) $(id).hidden = $(id).disabled = !supportsDayCycle;
  $('mountain-control').hidden = !mountains;
  $('water-controls').hidden =
    sky || grass || city || lanterns || custom || fireworks || newScene || community;
  $('play-water').hidden =
    !supportsPlay || sky || grass || city || lanterns || custom || fireworks || newScene || community;
  $('play-sky').hidden = !supportsPlay || !sky;
  $('play-grass').hidden = !supportsPlay || !grass;
  $('play-city').hidden = !supportsPlay || !city;
  $('play-lanterns').hidden = !supportsPlay || !lanterns;
  $('play-fireworks').hidden = !fireworks;
  for (const id of [...fireworksInputs, 'fireworks-map']) $(id).disabled = !fireworks || !online;
  syncFireworksLabels();
  $('meteor-button').hidden = !sky || (!cycling && $('sky').value !== '2');
  $('firefly-button').hidden = !grass || (!cycling && $('grass').value !== '2');
  $('route-map').setAttribute('aria-disabled', !online);
  for (const id of playButtons) $(id).disabled = !supportsPlay || !online;
  if ((!grass || !online) && gustHeld) stopGust(false);
  $('scene').disabled = !online || !supportsSky;
  $('sky').disabled = !online || !sky || cycling;
  $('grass').disabled = !online || !grass || cycling;
  $('city').disabled = !online || !city || cycling;
  $('mountains').disabled = !online || !mountains;
  for (const option of document.querySelectorAll('[data-landscape]'))
    option.hidden = option.disabled = !supportsNewScenes;
  window.studioConnection?.(supportsStudio, online);
  window.studioSceneChanged?.(scene);
}

function sendSettings() {
  clearTimeout(settingsTimer);
  if (!changedSettings.size) return pendingSettings;
  const fieldsToSend = supportsCity
    ? names
    : supportsLandscape
      ? landscapeNames
      : supportsSky
        ? skyNames
        : legacyNames;
  const mask = fieldsToSend.reduce(
    (flags, name, i) => (changedSettings.has(name) ? flags | (1 << i) : flags),
    0,
  );
  const fields = fieldsToSend.map((name) =>
    $(name).type === 'checkbox' ? Number($(name).checked) : Number($(name).value),
  );
  changedSettings.clear();
  if (!mask) return pendingSettings;
  const packet = supportsSky
    ? Uint8Array.of(mask & 255, mask >> 8, ...fields)
    : Uint8Array.of(mask, ...fields);
  const sent = pendingSettings.then(() => request('/api/settings', 'PUT', packet));
  pendingSettings = sent.catch(() => {});
  return sent;
}

function syncFireworksLabels() {
  $('fireworks-count-value').value = `${$('fireworks-count').value} 枚`;
  $('fireworks-size-value').value = `${$('fireworks-size').value} / 5`;
  const interval = Number($('fireworks-interval').value);
  $('fireworks-interval-value').value = interval ? `${interval} 秒` : '仅手动';
  $('fireworks-color-control').hidden = $('fireworks-palette').value !== '6';
}

function fireworkValues() {
  return Uint8Array.of(
    ...fireworksInputs.slice(0, 5).map((id) => Number($(id).value)),
    ...fromHex($('fireworks-color').value),
  );
}

function sendFireworks() {
  clearTimeout(fireworksTimer);
  if (!fireworksDirty) return pendingFireworks;
  fireworksDirty = false;
  const data = fireworkValues();
  const sent = pendingFireworks.then(() => request('/api/fireworks', 'PUT', data));
  pendingFireworks = sent.catch(() => {});
  return sent;
}

function handleFireworkInput() {
  syncFireworksLabels();
  fireworksDirty = true;
  clearTimeout(fireworksTimer);
  fireworksTimer = setTimeout(() => sendFireworks().catch(() => notice('烟花参数发送失败', true)), 200);
}

for (const id of fireworksInputs) $(id).addEventListener('input', handleFireworkInput);

function handleSettings(event) {
  changedSettings.add(event.target.id);
  syncLabels();
  clearTimeout(settingsTimer);
  settingsTimer = setTimeout(() => {
    sendSettings().catch(() => {
      notice('遥控设置发送失败', true);
      connect();
    });
  }, 125);
}

for (const name of names) {
  $(name).addEventListener('input', syncLabels);
  $(name).addEventListener('change', handleSettings);
}

function setOnline(value) {
  online = value;
  $('connection').classList.toggle('online', online);
  $('connection').querySelector('i').textContent = online ? '设备已连接' : '设备未连接';
  for (const id of [...names, ...deviceButtons]) $(id).disabled = !online;
  syncLabels();
  refreshEditor();
}

async function connect() {
  try {
    const response = await request('/api/state');
    const state = await response.json();
    supportsSky = Boolean(state.sky_supported);
    supportsLandscape = Boolean(state.landscape_supported);
    supportsCity = Boolean(state.city_supported);
    supportsLanterns = Boolean(state.lantern_supported);
    supportsPlay = Boolean(state.play_supported);
    supportsRain = Boolean(state.rain_supported);
    supportsStudio = Boolean(state.studio_supported);
    supportsFireworks = Boolean(state.fireworks_supported);
    supportsNewScenes = Boolean(state.landscapes_supported);
    supportsScenery = Boolean(state.scenery_supported);
    supportsLandscapeSunset = Boolean(state.landscape_sunset_supported);
    supportsStaticSprites = Boolean(state.static_sprites_supported);
    supportsClouds = Boolean(state.clouds_supported);
    if (!updatingClouds) cloudsHidden = state.clouds_hidden ?? 0;
    supportsDayCycle = Boolean(state.day_cycle_supported);
    supportsCommunity = Boolean(state.community_supported);
    updateCommunityStatus(state);
    loadCommunityOptions(state);
    loadDisplayOffset(state);
    if (!updatingDayCycle) dayCycle = state.day_cycle ?? 0;
    if (editorReadMode !== supportsStaticSprites) {
      drafts.forEach((item) => {
        item.loaded = false;
      });
      editorReadMode = supportsStaticSprites;
    }
    landscapeState = supportsNewScenes ? state.landscapes : undefined;
    window.prismLandscapes?.load(landscapeState, supportsScenery, supportsLandscapeSunset, supportsDayCycle);
    if (supportsFireworks && Array.isArray(state.fireworks) && state.fireworks.length === 8) {
      for (let i = 0; i < 5; i++) $(fireworksInputs[i]).value = state.fireworks[i];
      $('fireworks-color').value =
        '#' +
        state.fireworks
          .slice(5)
          .map((ch) => ch.toString(16).padStart(2, '0'))
          .join('');
    }
    for (const name of names) {
      const field = $(name);
      if (field.type === 'checkbox') field.checked = Boolean(state[name]);
      else if (name in state) field.value = state[name];
    }
    state.slots.forEach((value, i) => {
      saved[i] = Boolean(value);
    });
    syncLabels();
    saved[PLANT_SLOT] = Boolean(state.plant_custom);
    saved[BIRD_SLOT] = Boolean(state.bird_custom);
    saved[SIGN_SLOT] = Boolean(state.sign_custom);
    setOnline(state.online !== false);
    if (online) {
      const current = syncSpriteEditor(Number($('scene').value));
      if (current !== null) await selectSlot(current, true);
    }
  } catch (error) {
    setOnline(false);
    if (error.status === 401) location.assign('/login');
    else notice('连接失败，请检查当前网络后重试', true);
  }
}

async function action(code, x = 0, y = 0) {
  await request('/api/action', 'POST', new Uint8Array([code, x, y]));
}

async function playAction(code, ...data) {
  try {
    await sendSettings();
    await request('/api/action', 'POST', Uint8Array.of(code, ...data));
  } catch (error) {
    notice(error.detail || '互动指令未送达，请确认设备在线且场景已切换', true);
  }
}

function playPoint(event, element, keyboard = false) {
  if (keyboard && !event.detail) return [59, 59];
  const rect = element.getBoundingClientRect();
  const axis = (position) => Math.max(0, Math.min(119, Math.floor(position * 120)));
  return [axis((event.clientX - rect.left) / rect.width), axis((event.clientY - rect.top) / rect.height)];
}

const routeMap = $('route-map'),
  routeContext = routeMap.getContext('2d');
let points = [],
  routePointer = null;
function drawRoute() {
  routeContext.clearRect(0, 0, routeMap.width, routeMap.height);
  routeContext.strokeStyle = '#78efd0';
  routeContext.lineWidth = 3;
  routeContext.beginPath();
  points.forEach(([x, y], i) => {
    if (i) routeContext.lineTo(x * 2, y * 1.5);
    else routeContext.moveTo(x * 2, y * 1.5);
  });
  routeContext.stroke();
  if (!points.length) {
    routeContext.fillStyle = '#a3b8b2';
    routeContext.font = '14px system-ui';
    routeContext.fillText('在这里画一条飞行路线', 50, 95);
  }
}
routeMap.addEventListener('pointerdown', (event) => {
  if (!supportsPlay || !online || routePointer !== null || event.button !== 0) return;
  routeMap.setPointerCapture(event.pointerId);
  routePointer = event.pointerId;
  points = [playPoint(event, routeMap)];
  drawRoute();
});
routeMap.addEventListener('pointermove', (event) => {
  if (event.pointerId !== routePointer) return;
  const point = playPoint(event, routeMap);
  const [x, y] = points.at(-1);
  if (Math.abs(x - point[0]) + Math.abs(y - point[1]) < 5) return;
  if (points.length >= 40) points = points.filter((_, i) => i % 2 === 0);
  points.push(point);
  drawRoute();
});
routeMap.addEventListener('pointerup', (event) => {
  if (event.pointerId !== routePointer) return;
  const point = playPoint(event, routeMap);
  const last = points.at(-1);
  if (point[0] !== last[0] || point[1] !== last[1]) points.push(point);
  routePointer = null;
  drawRoute();
});
for (const name of ['pointercancel', 'lostpointercapture']) {
  routeMap.addEventListener(name, (event) => {
    if (event.pointerId === routePointer) routePointer = null;
  });
}
$('route-send').onclick = () => {
  const route =
    points.length < 2
      ? [
          [12, 72],
          [30, 50],
          [60, 33],
          [88, 52],
          [108, 72],
        ]
      : points;
  const count = Math.min(20, route.length);
  const path = Array.from(
    { length: count },
    (_, i) => route[Math.round((i * (route.length - 1)) / (count - 1))],
  );
  return playAction(6, Number($('route-bird').value), ...path.flat());
};
drawRoute();

let gustHeld = false,
  gustTimer,
  gustFlight = null;
function sendGust(on) {
  gustFlight = (gustFlight || Promise.resolve()).then(() => playAction(8, Number(on)));
  const current = gustFlight;
  current.finally(() => {
    if (gustFlight === current) gustFlight = null;
  });
}
function startGust() {
  if (gustHeld || $('gust-button').disabled) return;
  gustHeld = true;
  $('gust-button').setAttribute('aria-pressed', true);
  sendGust(true);
  gustTimer = setInterval(() => {
    if (document.hidden) stopGust();
    else if (!gustFlight && gustHeld) sendGust(true);
  }, 4000);
}
function stopGust(send = true) {
  if (!gustHeld) return;
  gustHeld = false;
  $('gust-button').setAttribute('aria-pressed', false);
  clearInterval(gustTimer);
  if (send) sendGust(false);
}
$('gust-button').onpointerdown = (event) => {
  if (event.button !== 0) return;
  $('gust-button').setPointerCapture(event.pointerId);
  startGust();
};
for (const type of ['pointerup', 'pointercancel', 'lostpointercapture', 'blur']) {
  $('gust-button').addEventListener(type, () => stopGust());
}
$('gust-button').onkeydown = (event) => {
  if (![' ', 'Enter'].includes(event.key)) return;
  event.preventDefault();
  startGust();
};
$('gust-button').onkeyup = (event) => {
  if (![' ', 'Enter'].includes(event.key)) return;
  event.preventDefault();
  stopGust();
};

$('toy-map').onclick = (event) => playAction(5, ...playPoint(event, $('toy-map'), true));
$('meteor-button').onclick = () => playAction(7, 17, 18);
$('firefly-button').onclick = () => playAction(9, 60, 93);
$('red-light').onclick = () => playAction(10, 1);
$('green-light').onclick = () => playAction(10, 0);
$('paint-sign').onclick = () => $('scene-pixel-editor').scrollIntoView({ block: 'nearest' });
$('lantern-map').onclick = (event) =>
  playAction(Number($('lantern-color').value), ...playPoint(event, $('lantern-map'), true));
$('fireworks-map').onclick = async (event) => {
  const [x, y] = playPoint(event, $('fireworks-map'), true);
  try {
    await sendSettings();
    await sendFireworks();
    await request('/api/action', 'POST', Uint8Array.of(14, x, Math.floor((y * 86) / 120)));
  } catch (error) {
    notice(error.detail || '烟花发射指令未送达', true);
  }
};

$('feed-map').onclick = async (event) => {
  const rect = $('feed-map').getBoundingClientRect();
  const posX = event.detail ? (event.clientX - rect.left) / rect.width : 0.5;
  const posY = event.detail ? (event.clientY - rect.top) / rect.height : 0.5;
  const axis = (position) => Math.max(0, Math.min(119, Math.floor(position * 120)));
  try {
    await action(1, axis(posX), axis(posY));
    const ring = $('feed-map').querySelector('i');
    ring.style.left = `${posX * 100}%`;
    ring.style.top = `${posY * 100}%`;
    ring.classList.remove('active');
    requestAnimationFrame(() => requestAnimationFrame(() => ring.classList.add('active')));
  } catch (error) {
    notice('投喂发送失败', true);
  }
};
$('burst').onclick = () => action(2).catch(() => notice('气泡喷泉发送失败', true));
$('calibrate').onclick = async () => {
  try {
    await sendSettings();
    await action(3);
    notice('方向标记已显示');
  } catch (error) {
    notice('校准发送失败', true);
  }
};
$('save-settings').onclick = async () => {
  try {
    await sendSettings();
    await sendFireworks();
    await window.prismLandscapes?.flush();
    await action(4);
    notice('场景设置已保存');
  } catch (error) {
    notice('设置保存失败', true);
  }
};
$('connection').onclick = connect;
const relayStatus = {
  disabled: '未启用',
  wifi: '等待路由器连接',
  connecting: '正在同步贴图',
  online: '已连接',
  auth: '设备密钥有误',
  error: '连接失败，请检查 TCP 地址、端口和服务器',
};

async function updateNetwork(fill = false) {
  try {
    const state = await (await request('/api/network')).json();
    viewType = 'local';
    $('network').hidden = false;
    $('network-status').textContent =
      `路由器 ${state.sta ? '已连接' : '未连接'} · 远控 ${relayStatus[state.relay]}`;
    if (fill) {
      $('wifi-ssid').value = state.ssid;
      $('relay-url').value = state.url;
      $('wifi-password').placeholder = state.has_password ? '留空保留已保存的密码' : '开放网络可留空';
      $('relay-token').placeholder = state.has_token ? '留空保留现有密钥' : '填写服务器的设备密钥';
    }
  } catch (error) {
    if (error.status === 404) {
      viewType = 'remote';
      await updateOta();
    } else if (error.status === 401) location.assign('/login');
  }
}

$('network-form').onsubmit = async (event) => {
  event.preventDefault();
  const button = event.currentTarget.querySelector('button');
  const fields = [
    ['wifi-ssid', 33],
    ['wifi-password', 65],
    ['relay-url', 192],
    ['relay-token', 65],
  ];
  const packet = new Uint8Array(fields.reduce((total, [, size]) => total + size, 0));
  const encoder = new TextEncoder();
  let offset = 0;
  for (const [id, size] of fields) {
    let value = $(id).value;
    if (id === 'relay-url') value = value.trim();
    if (id === 'relay-token') value = value.trim();
    const bytes = encoder.encode(value);
    if (bytes.length >= size) {
      notice('联网设置中有字段超出字节限制', true);
      return;
    }
    packet.set(bytes, offset);
    offset += size;
  }
  button.disabled = true;
  try {
    await request('/api/network', 'PUT', packet);
    $('wifi-password').value = $('relay-token').value = '';
    await updateNetwork(true);
    notice('联网设置已保存，设备将重新连接路由器');
  } catch (error) {
    notice(error.status === 400 ? '请检查 Wi-Fi 密码、TCP 地址和设备密钥格式' : '保存联网设置失败', true);
  } finally {
    button.disabled = false;
  }
};

const otaStages = {
  queued: '等待设备领取固件',
  writing: '正在写入',
  rebooting: '正在重启并验证',
  updated: '升级完成',
  failed: '设备未通过校验或写入失败',
  rolled_back: '启动验证失败，已回退',
  timed_out: '等待设备超时',
};
const runningStages = new Set(['queued', 'writing', 'rebooting']);
let otaSubmitting = false;
let otaState = null;
const otaUploadErrors = {
  401: '登录已过期，请重新登录远控页。',
  403: '服务器拒绝了请求来源。请从服务器启动时显示的网页地址打开远控页。',
  404: '找不到上传入口。请更新 Windows 部署包，重启服务并刷新网页。',
  409: '设备当前离线、正在升级，或上传会话已过期。请查看当前状态后重试。',
  413: '网页转发层限制了上传大小。请用鱼缸服务的内网直连地址重试。',
  415: '服务器拒绝了上传格式，请重新选择固件文件。',
};

function showOta(state) {
  otaState = state;
  const { job } = state;
  const percent = job ? Math.floor((100 * job.written) / job.total) : 0;
  const busy = state.installing || (job && runningStages.has(job.state));
  const progress = $('ota-progress');
  $('ota-panel').hidden = false;
  if (job) {
    const tag = job.state === 'writing' ? ` ${percent}%` : '';
    $('ota-status').textContent = `${job.version} · ${otaStages[job.state]}${tag}`;
  } else {
    $('ota-status').textContent = state.supported
      ? state.online
        ? '设备就绪。请选择 neon_aquarium.bin 应用固件。'
        : '等待已支持 OTA 的设备上线。'
      : '首次请通过 USB 刷入支持双分区 OTA 的固件。';
  }
  progress.hidden = !job || !busy;
  progress.value = percent;
  $('ota-submit').disabled = $('ota-file').disabled =
    otaSubmitting || !state.online || !state.supported || Boolean(busy);
}

async function updateOta() {
  if (otaSubmitting) return;
  try {
    showOta(await (await request('/api/ota')).json());
  } catch (error) {
    if (error.status === 404) $('ota-panel').hidden = true;
    if (error.status === 401) location.assign('/login');
  }
}

async function uploadFirmware(file) {
  if (!otaState?.upload_chunk_bytes) {
    return (await request('/api/ota', 'POST', file, 90000)).json();
  }
  const manifest = new DataView(new ArrayBuffer(4));
  manifest.setUint32(0, file.size);
  const { id, chunk_bytes: advertisedSize } = await (
    await request('/api/ota/upload', 'POST', manifest)
  ).json();
  if (!id || !Number.isInteger(advertisedSize) || advertisedSize <= 0)
    throw new Error('服务器返回了无效的上传信息');
  const progress = $('ota-progress');
  const minimumChunk = 4096;
  let chunkSize = advertisedSize;
  progress.value = 0;
  progress.hidden = false;
  for (let offset = 0; offset < file.size; ) {
    const end = Math.min(file.size, offset + chunkSize);
    const chunk = file.slice(offset, end, 'application/octet-stream');
    const path = `/api/ota/upload/${encodeURIComponent(id)}/${offset}`;
    const send = async () => (await request(path, 'POST', chunk, 60000)).json();
    let result;
    try {
      result = await send().catch((error) => {
        if (!error.status || [502, 503, 504].includes(error.status)) return send();
        throw error;
      });
    } catch (error) {
      if (error.status !== 413 || chunk.size <= minimumChunk) throw error;
      chunkSize = Math.max(minimumChunk, Math.floor(chunk.size / 2));
      continue;
    }
    if (result.received !== end || Boolean(result.complete) !== (end === file.size)) {
      throw new Error('服务器返回的写入位置与文件不一致，请重新上传。');
    }
    offset = end;
    progress.value = Math.floor((100 * offset) / file.size);
    $('ota-status').textContent = `正在上传固件到服务器… ${progress.value}%`;
  }
  return null;
}

$('ota-form').onsubmit = async (event) => {
  event.preventDefault();
  const file = $('ota-file').files[0];
  if (!file || otaSubmitting) return;
  const feedback = $('ota-error');
  feedback.hidden = true;
  otaSubmitting = true;
  $('ota-submit').disabled = $('ota-file').disabled = true;
  $('ota-status').textContent = '正在上传固件到服务器…';
  try {
    if (otaState?.capacity && file.size > otaState.capacity) {
      throw new Error('文件超过备用分区容量。请选择签名后的独立应用固件 neon_aquarium.bin。');
    }
    const state = await uploadFirmware(file);
    $('ota-file').value = '';
    if (state) showOta(state);
    else $('ota-status').textContent = '文件已上传，等待设备领取固件。';
  } catch (error) {
    const reason =
      error.detail ||
      otaUploadErrors[error.status] ||
      (error.name === 'TimeoutError'
        ? '上传请求超时，请检查连接后再试。'
        : error.name === 'TypeError'
          ? '网页无法连接服务器，请检查远控地址和网络。'
          : error.status
            ? '服务器处理上传时出错。'
            : error.message);
    feedback.textContent = error.status ? `HTTP ${error.status} · ${reason}` : reason;
    feedback.hidden = false;
  } finally {
    otaSubmitting = false;
    await updateOta();
  }
};

selectSlot(0);
connect();
updateNetwork(true);
setInterval(async () => {
  if (document.hidden) return;
  if (viewType !== 'remote') {
    await updateNetwork(viewType === null);
    if ($('scene').value !== '13' && !supportsDisplayOffset) return;
  } else {
    updateOta();
  }
  try {
    const state = await (await request('/api/state')).json();
    updateCommunityStatus(state);
    const hadCommunityOptions = supportsCommunityOptions;
    loadCommunityOptions(state);
    loadDisplayOffset(state);
    if (hadCommunityOptions !== supportsCommunityOptions) syncLabels();
    if (
      (state.online !== false) !== online ||
      (state.online &&
        (Boolean(state.sky_supported) !== supportsSky ||
          Boolean(state.landscape_supported) !== supportsLandscape ||
          Boolean(state.city_supported) !== supportsCity ||
          Boolean(state.lantern_supported) !== supportsLanterns ||
          Boolean(state.play_supported) !== supportsPlay ||
          Boolean(state.rain_supported) !== supportsRain ||
          Boolean(state.studio_supported) !== supportsStudio ||
          Boolean(state.fireworks_supported) !== supportsFireworks ||
          Boolean(state.landscapes_supported) !== supportsNewScenes ||
          Boolean(state.scenery_supported) !== supportsScenery ||
          Boolean(state.landscape_sunset_supported) !== supportsLandscapeSunset ||
          Boolean(state.static_sprites_supported) !== supportsStaticSprites ||
          Boolean(state.clouds_supported) !== supportsClouds ||
          Boolean(state.day_cycle_supported) !== supportsDayCycle ||
          Boolean(state.community_supported) !== supportsCommunity))
    ) {
      if (state.online) await connect();
      else setOnline(false);
    }
  } catch (error) {
    if (error.status === 401) location.assign('/login');
    else if (online) setOnline(false);
  }
}, 5000);

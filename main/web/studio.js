'use strict';

(() => {
  const CHUNK = 1400,
    HEADER = 40,
    KEY = 8,
    TITLE = 32,
    PALETTE_BYTES = 48;
  const utf8 = new TextEncoder(),
    text = new TextDecoder();
  const itemKey = /^[astp][0-9a-f]{7}$/;
  const labels = [
    '鱼缸',
    '天空',
    '草原风车',
    '落日城市',
    '孔明灯',
    '自定义',
    '烟花',
    '极光雪山',
    '深海水母',
    '夜行列车',
    '海岸灯塔',
    '秋叶庭院',
    '环星航行',
    '实时鱼缸',
  ];
  const targets = [
    '自定义场景',
    '鱼 1',
    '鱼 2',
    '鱼 3',
    '水草',
    '鸟儿',
    '城市招牌',
    '螃蟹',
    '叠加内容',
    '节目单',
    '水母伞盖',
    '列车车身',
    '灯塔帆船',
    '庭院叶片',
    '航行飞船',
    '风筝',
    '孔明灯灯罩',
    '烟花绽放图案',
    '雪山轮廓',
  ];
  const types = { a: '场景动画', s: '物品贴图', t: '主题', p: '节目单' };
  const codes = {
    0: '切换场景或天气',
    1: '投喂',
    2: '气泡喷泉',
    5: '放漂浮玩具',
    7: '放流星',
    9: '惊起萤火虫',
    10: '切换交通灯',
    11: '放暖金灯',
    12: '放红灯',
    13: '放粉灯',
    14: '发射烟花',
  };
  const errors = [
    '',
    '作品或依赖素材不存在',
    '数据不完整或参数有误',
    'TF 卡读写失败',
    '未检测到 TF 卡。请插入 FAT32 卡后重新上电，再点刷新。',
    '作品正在使用或有另一个上传在进行',
  ];
  const art = $('studio-canvas'),
    brush = art.getContext('2d');
  let items = [],
    bindings = Array(10).fill(''),
    showStep = 0;
  let activeScene = 0;
  let enabled = false,
    mounted = false,
    busy = false,
    connectionEpoch = 0,
    refreshed = false;
  let drawing,
    preview,
    project,
    frame,
    selectedInk = 3,
    erase = false,
    history = [],
    dirty = false;
  let show = { id: '', steps: [] };

  const bytes = (size) => new Uint8Array(size);
  const view = (data) => new DataView(data.buffer, data.byteOffset, data.byteLength);
  const read16 = (data, pos) => view(data).getUint16(pos, true);
  const read32 = (data, pos) => view(data).getUint32(pos, true);
  const write16 = (data, pos, value) => view(data).setUint16(pos, value, true);
  const write32 = (data, pos, value) => view(data).setUint32(pos, value, true);
  const field = (data, from, size) => text.decode(data.subarray(from, from + size)).split('\0')[0];
  const bounds = (value, min, max) => Math.min(max, Math.max(min, Math.trunc(Number(value)) || min));
  const option = (value, label) => new Option(label, value);

  function dimensions(kind) {
    return kind === 'a' ? [60, 60] : [24, 16];
  }

  function blank(kind) {
    const [width, height] = dimensions(kind);
    return bytes(width * height);
  }

  function named(value) {
    const title = value.trim();
    const out = utf8.encode(title);
    if (!title || title.includes('\0') || out.length >= TITLE)
      throw new Error('请输入名称，中文最多约 10 个字');
    return title;
  }

  function header(kind, title, speed, count, size) {
    const out = bytes(size);
    out.set(utf8.encode('PFS1'));
    out.set(utf8.encode(named(title)), 4);
    out[36] = kind.charCodeAt(0);
    out[37] = speed;
    out[38] = count;
    return out;
  }

  function newId(kind) {
    let id;
    do {
      id = kind + (crypto.getRandomValues(new Uint32Array(1))[0] & 0x0fffffff).toString(16).padStart(7, '0');
    } while (items.some((entry) => entry.id === id));
    return id;
  }

  function fillSelect(select, list, selected, placeholder) {
    select.replaceChildren(
      ...(placeholder === undefined ? [] : [option('', placeholder)]),
      ...list.map(([value, name]) => option(value, name)),
    );
    if ([...select.options].some((entry) => entry.value === selected)) select.value = selected;
  }

  async function rpc(packet) {
    const response = await request('/api/studio', 'POST', packet);
    const reply = new Uint8Array(await response.arrayBuffer());
    if (!reply.length || reply[0]) {
      const error = new Error(errors[reply[0]] || '设备返回了无效的数据');
      error.code = reply[0];
      throw error;
    }
    return reply.subarray(1);
  }

  function keyPacket(op, id) {
    const packet = bytes(1 + KEY);
    packet[0] = op;
    if (id) packet.set(utf8.encode(id), 1);
    return packet;
  }

  function indexed(op, offset) {
    const packet = Uint8Array.of(op, 0, 0);
    write16(packet, 1, offset);
    return packet;
  }

  function progress(value, total) {
    const bar = $('studio-progress');
    bar.hidden = !total;
    if (total) {
      bar.max = total;
      bar.value = value;
    }
  }

  async function readItem(entry, showProgress = true) {
    const out = bytes(entry.size);
    const packet = bytes(13);
    packet.set(keyPacket(2, entry.id));
    for (let offset = 0; offset < out.length; ) {
      write32(packet, 9, offset);
      const data = await rpc(packet);
      if (!data.length || offset + data.length > out.length) throw new Error('作品长度已变，请刷新素材');
      out.set(data, offset);
      offset += data.length;
      if (showProgress) progress(offset, out.length);
    }
    return out;
  }

  async function writeItem(id, data, showProgress = true) {
    const nonce = crypto.getRandomValues(new Uint32Array(1))[0] || 1;
    try {
      for (let offset = 0; offset < data.length; offset += CHUNK) {
        const part = data.subarray(offset, offset + CHUNK);
        const packet = bytes(21 + part.length);
        packet.set(keyPacket(3, id));
        write32(packet, 9, nonce);
        write32(packet, 13, offset);
        write32(packet, 17, data.length);
        packet.set(part, 21);
        await rpc(packet);
        if (showProgress) progress(offset + part.length, data.length);
      }
    } catch (error) {
      const cancellation = Uint8Array.of(9, 0, 0, 0, 0);
      write32(cancellation, 1, nonce);
      await rpc(cancellation).catch(() => {});
      throw error;
    }
  }

  async function readIndex() {
    const next = [];
    for (let offset = 0; offset !== 65535; ) {
      const data = await rpc(indexed(1, offset));
      const cursor = read16(data, 0);
      if (cursor !== 65535 && cursor <= offset) throw new Error('素材目录发生变化，请刷新');
      for (let pos = 2; pos + 44 <= data.length; pos += 44) {
        next.push({ id: field(data, pos, 8), title: field(data, pos + 8, 32), size: read32(data, pos + 40) });
      }
      offset = cursor;
    }
    items = next.sort((a, b) => a.title.localeCompare(b.title, 'zh-CN'));
    updateLists();
  }

  function updateLists() {
    const byType = (kind) => items.filter((it) => it.id[0] === kind).map((it) => [it.id, it.title]);
    fillSelect($('custom-pick'), byType('a'), bindings[0], '选择已保存的动画');
    fillSelect($('show-items'), byType('p'), $('show-items').value || bindings[9], '选择一个节目');
    fillSelect(
      $('library-items'),
      items.map((it) => [it.id, `${it.title} · ${types[it.id[0]]}`]),
      $('library-items').value,
      '选择一个作品',
    );
    updateTargets();
  }

  function updateTargets() {
    const kind = $('library-items').value[0];
    const activeTargets = Array.from({ length: bindings.length }, (_, i) => i);
    const allowed =
      kind === 'a'
        ? [0, 8]
        : kind === 's'
          ? activeTargets.filter((i) => i !== 0 && i !== 8 && i !== 9)
          : kind === 'p'
            ? [9]
            : kind === 't'
              ? []
              : activeTargets;
    const value = $('library-target').value;
    fillSelect(
      $('library-target'),
      allowed.map((i) => [String(i), targets[i] + (bindings[i] ? ' · 使用中' : '')]),
      value,
    );
    $('library-target').disabled = !allowed.length;
    $('library-apply').disabled = !kind;
    $('library-edit').disabled = !['a', 'p'].includes(kind);
    $('library-remove').disabled = !kind;
    $('library-clear').disabled = !allowed.length;
  }

  function updateControls() {
    $('studio-controls').disabled = !enabled || !mounted || busy;
    $('studio-animation-tools').disabled = !enabled || !mounted || busy;
    $('studio-refresh').disabled = !enabled || busy;
    $('custom-scene').disabled = !mounted;
    $('custom-pick').disabled = !enabled || !mounted || busy;
  }

  async function readInfo() {
    const data = await rpc(supportsStaticSprites ? Uint8Array.of(0, 1) : Uint8Array.of(0));
    if (![89, 129, 161].includes(data.length)) throw new Error('TF 卡状态格式无效');
    mounted = true;
    bindings = Array.from({ length: (data.length - 9) / KEY }, (_, i) =>
      field(data, 8 + i * KEY + (i >= 10 ? 1 : 0), KEY),
    );
    showStep = data[88];
    const free = read32(data, 4),
      total = read32(data, 0);
    $('studio-storage').textContent =
      `TF 卡可用 · 剩余 ${(free / 1024).toFixed(1)} / ${(total / 1024).toFixed(1)} GiB` +
      (bindings[9] ? (showStep ? ` · 节目第 ${showStep} 段` : ' · 已选择节目') : '');
    updateControls();
  }

  async function syncClock() {
    const packet = bytes(7);
    packet[0] = 8;
    write32(packet, 1, Math.floor(Date.now() / 1000));
    view(packet).setInt16(5, -new Date().getTimezoneOffset(), true);
    await rpc(packet);
  }

  async function run(work, done = '') {
    if (!enabled || busy) return;
    busy = true;
    updateControls();
    $('studio-status').textContent = '正在和设备通信…';
    const reflectStatus = (message) => {
      const state = $('scene-asset-status');
      state.hidden = !message || activeScene !== 5;
      state.textContent = message;
    };
    reflectStatus('正在和设备通信…');
    try {
      await work();
      $('studio-status').textContent = done;
      reflectStatus(done);
    } catch (error) {
      if (error.code === 4) {
        mounted = false;
        $('studio-storage').textContent = errors[4];
      }
      $('studio-status').textContent = error.detail || error.message;
      reflectStatus(error.detail || error.message);
      if (error.status === 401) location.assign('/login');
    } finally {
      progress(0, 0);
      busy = false;
      updateControls();
      if (enabled && !refreshed) refresh(connectionEpoch);
    }
  }

  function refresh(epoch) {
    if (!enabled || busy || epoch !== connectionEpoch) return;
    refreshed = true;
    run(async () => {
      await readInfo();
      await readIndex();
      await syncClock();
    });
  }

  window.studioConnection = (supported, connected) => {
    $('studio').hidden = !supported;
    const connectedNow = supported && connected;
    if (enabled === connectedNow) return;
    enabled = connectedNow;
    connectionEpoch++;
    refreshed = false;
    if (!enabled) {
      $('studio-storage').textContent = '设备未连接';
    } else {
      refresh(connectionEpoch);
    }
    updateControls();
  };
  $('studio-refresh').onclick = () => refresh(connectionEpoch);
  setInterval(() => {
    if (!document.hidden && enabled && mounted && !busy && bindings[9]) readInfo().catch(() => {});
  }, 15000);

  function activateTab(tab) {
    for (const button of document.querySelectorAll('[data-studio-tab]')) {
      button.setAttribute('aria-pressed', String(button.dataset.studioTab === tab));
    }
    for (const panel of document.querySelectorAll('[data-studio-panel]'))
      panel.hidden = panel.dataset.studioPanel !== tab;
  }

  for (const button of document.querySelectorAll('[data-studio-tab]')) {
    button.onclick = () => activateTab(button.dataset.studioTab);
  }
  window.studioSceneChanged = (value) => {
    if (activeScene !== value) $('scene-asset-status').hidden = true;
    activeScene = value;
    const inline = activeScene === 5;
    const tools = $('studio-animation-tools');
    const destination = $(inline ? 'custom-animation-settings' : 'studio-draw-home');
    if (tools.parentElement !== destination) {
      destination.append(tools);
      const tab = document.querySelector('[data-studio-tab="draw"]');
      if (tab) {
        tab.hidden = inline;
        if (inline && tab.getAttribute('aria-pressed') === 'true') activateTab('library');
      }
    }
    $('library-capture').hidden = $('scene-pixel-editor').hidden;
  };

  function newProject() {
    stopPreview();
    project = {
      id: '',
      kind: 'a',
      speed: 6,
      title: '',
      palette: Uint8Array.from(colors.flatMap(fromHex)),
      frames: [blank('a')],
    };
    frame = 0;
    history = [];
    dirty = false;
    loadFields();
  }

  function loadFields() {
    $('studio-name').value = project.title;
    $('studio-fps').value = project.speed;
    $('studio-count').value = project.frames.length;
    [art.width, art.height] = dimensions(project.kind);
    updateFrames();
    paintArt();
  }

  function inkColor(index) {
    return spriteColor(project.palette, index);
  }

  function paintArt(index = frame, playing = false) {
    const pixels = project.frames[index];
    const prev = !playing && $('studio-onion').checked ? project.frames[index - 1] : null;
    brush.clearRect(0, 0, art.width, art.height);
    brush.fillStyle = '#000000';
    brush.fillRect(0, 0, art.width, art.height);
    for (let y = 0; y < art.height; y++) {
      for (let x = 0; x < art.width; x++) {
        const i = y * art.width + x,
          ink = pixels[i];
        if (ink) brush.fillStyle = inkColor(ink);
        else if (prev?.[i]) brush.fillStyle = '#394e67';
        else if (!playing && ((x >> 2) + (y >> 2)) % 2) brush.fillStyle = '#10181e';
        else continue;
        brush.fillRect(x, y, 1, 1);
      }
    }
  }

  function updateFrames() {
    const options = project.frames.map((_, i) => [String(i), `第 ${i + 1} 帧 / ${project.frames.length}`]);
    fillSelect($('studio-frame'), options, String(frame));
    $('studio-prev').disabled = $('studio-copy').disabled = frame === 0;
    $('studio-next').disabled = frame + 1 >= project.frames.length;
    $('studio-undo').disabled = !history.length;
    $('studio-erase').setAttribute('aria-pressed', String(erase));
    $('studio-color').value = inkColor(selectedInk);
    for (const button of $('studio-palette').children) {
      const ink = Number(button.dataset.ink);
      button.setAttribute('aria-pressed', String(ink === (erase ? 0 : selectedInk)));
      if (ink) button.style.backgroundColor = inkColor(ink);
    }
  }

  function remember() {
    history.push({ frame, pixels: project.frames[frame].slice(), palette: project.palette.slice() });
    if (history.length > 32) history.shift();
    dirty = true;
    $('studio-undo').disabled = false;
  }

  function stopPreview() {
    clearInterval(preview);
    preview = null;
    $('studio-preview').textContent = '循环预览';
    $('studio-preview').setAttribute('aria-pressed', 'false');
  }

  function moveFrame(index) {
    stopPreview();
    frame = bounds(index, 0, project.frames.length - 1);
    updateFrames();
    paintArt();
  }

  function point(event) {
    return [
      bounds(
        ((event.clientX - art.getBoundingClientRect().left) * art.width) / art.clientWidth,
        0,
        art.width - 1,
      ),
      bounds(
        ((event.clientY - art.getBoundingClientRect().top) * art.height) / art.clientHeight,
        0,
        art.height - 1,
      ),
    ];
  }

  function stroke(from, to) {
    const count = Math.max(1, Math.abs(to[0] - from[0]), Math.abs(to[1] - from[1]));
    for (let i = 0; i <= count; i++) {
      const x = Math.round(from[0] + ((to[0] - from[0]) * i) / count);
      const y = Math.round(from[1] + ((to[1] - from[1]) * i) / count);
      project.frames[frame][y * art.width + x] = erase ? 0 : selectedInk;
    }
    paintArt();
  }

  art.onpointerdown = (event) => {
    if (!mounted || busy || drawing || event.button !== 0) return;
    stopPreview();
    art.setPointerCapture(event.pointerId);
    remember();
    drawing = { id: event.pointerId, point: point(event) };
    stroke(drawing.point, drawing.point);
  };
  art.onpointermove = (event) => {
    if (event.pointerId !== drawing?.id) return;
    const next = point(event);
    stroke(drawing.point, next);
    drawing.point = next;
  };
  for (const type of ['pointerup', 'pointercancel', 'lostpointercapture']) {
    art.addEventListener(type, (event) => {
      if (event.pointerId === drawing?.id) drawing = null;
    });
  }

  for (let i = 0; i < 16; i++) {
    const button = document.createElement('button');
    button.type = 'button';
    button.dataset.ink = i;
    button.classList.toggle('transparent', !i);
    button.setAttribute('aria-label', i ? `颜色 ${i}` : '透明');
    button.onclick = () => {
      if (i) selectedInk = i;
      erase = !i;
      updateFrames();
    };
    $('studio-palette').append(button);
  }

  $('studio-erase').onclick = () => {
    erase = !erase;
    updateFrames();
  };
  $('studio-color').onchange = () => {
    stopPreview();
    remember();
    project.palette.set(fromHex($('studio-color').value), selectedInk * 3);
    erase = false;
    updateFrames();
    paintArt();
  };
  $('studio-onion').onchange = () => {
    stopPreview();
    paintArt();
  };
  $('studio-name').oninput = () => {
    dirty = true;
  };
  $('studio-fps').onchange = () => {
    project.speed = bounds($('studio-fps').value, 1, 12);
    $('studio-fps').value = project.speed;
    stopPreview();
    paintArt();
    dirty = true;
  };
  $('studio-count').onchange = () => {
    const count = bounds($('studio-count').value, 1, 60);
    if (count < project.frames.length && !confirm('缩短后，后面的帧会从当前画稿中移除。继续吗？')) {
      $('studio-count').value = project.frames.length;
      return;
    }
    const next = project.frames.slice(0, count);
    while (next.length < count) next.push(blank(project.kind));
    history = [];
    project.frames = next;
    dirty = true;
    $('studio-count').value = count;
    moveFrame(Math.min(frame, count - 1));
  };
  $('studio-frame').onchange = () => moveFrame($('studio-frame').value);
  $('studio-prev').onclick = () => moveFrame(frame - 1);
  $('studio-next').onclick = () => moveFrame(frame + 1);
  $('studio-copy').onclick = () => {
    if (!frame) return;
    stopPreview();
    remember();
    project.frames[frame] = project.frames[frame - 1].slice();
    paintArt();
  };
  $('studio-clear').onclick = () => {
    stopPreview();
    remember();
    project.frames[frame].fill(0);
    paintArt();
  };
  $('studio-undo').onclick = () => {
    const edit = history.pop();
    if (!edit) return;
    project.frames[edit.frame] = edit.pixels;
    project.palette = edit.palette;
    moveFrame(edit.frame);
  };
  $('studio-preview').onclick = () => {
    if (preview) {
      stopPreview();
      paintArt();
      return;
    }
    const start = performance.now(),
      speed = project.speed;
    paintArt(frame, true);
    preview = setInterval(
      () =>
        paintArt(
          (frame + Math.floor(((performance.now() - start) * speed) / 1000)) % project.frames.length,
          true,
        ),
      1000 / speed,
    );
    $('studio-preview').textContent = '停止预览';
    $('studio-preview').setAttribute('aria-pressed', 'true');
  };
  $('studio-new').onclick = () => {
    if (!dirty || confirm('当前画稿尚未保存，仍要新建吗？')) newProject();
  };

  function animationBytes(animation) {
    const count = animation.frames.length,
      pixels = animation.frames[0].length;
    const data = header(
      animation.kind,
      animation.title,
      animation.speed,
      count,
      HEADER + PALETTE_BYTES + (count * pixels) / 2,
    );
    data.set(animation.palette, HEADER);
    animation.frames.forEach((image, i) => {
      const offset = HEADER + PALETTE_BYTES + (i * pixels) / 2;
      for (let p = 0; p < pixels; p += 2) data[offset + p / 2] = image[p] | (image[p + 1] << 4);
    });
    return data;
  }

  function loadAnimation(id, data) {
    if (id[0] !== 'a') throw new Error('物品贴图请在对应场景绘制');
    stopPreview();
    const kind = 'a',
      [width, height] = dimensions(kind),
      pixels = width * height,
      count = data[38];
    const frames = Array.from({ length: count }, (_, i) => {
      const image = bytes(pixels);
      const offset = HEADER + PALETTE_BYTES + (i * pixels) / 2;
      for (let p = 0; p < pixels; p += 2) {
        const packed = data[offset + p / 2];
        image[p] = packed & 15;
        image[p + 1] = packed >> 4;
      }
      return image;
    });
    project = {
      id,
      kind,
      speed: data[37],
      title: field(data, 4, TITLE),
      palette: data.slice(HEADER, HEADER + PALETTE_BYTES),
      frames,
    };
    frame = 0;
    history = [];
    dirty = false;
    loadFields();
    activateTab('draw');
  }

  function settingsValues() {
    return Uint8Array.from(
      names.map((name) => ($(name).type === 'checkbox' ? Number($(name).checked) : Number($(name).value))),
    );
  }

  async function sendValues(data, mask = 0xfff) {
    await request('/api/settings', 'PUT', Uint8Array.of(mask & 255, mask >> 8, ...data));
  }

  async function bind(target, id) {
    const packet = bytes(10);
    packet[0] = 5;
    packet[1] = target;
    if (id) packet.set(utf8.encode(id), 2);
    await rpc(packet);
    bindings[target] = id;
    updateLists();
    refreshObjectEditor(target);
  }

  async function displayCustom(id) {
    if (bindings[9]) await bind(9, '');
    await bind(0, id);
    const data = settingsValues();
    data[7] = 5;
    await sendValues(data, 1 << 7);
    $('scene').value = '5';
    syncLabels();
  }

  async function saveProject(asNew, display) {
    project.title = named($('studio-name').value);
    project.speed = bounds($('studio-fps').value, 1, 12);
    const id = !asNew && project.id ? project.id : newId(project.kind);
    await writeItem(id, animationBytes(project));
    project.id = id;
    dirty = false;
    await readIndex();
    if (display) await displayCustom(id);
  }

  $('custom-pick').onchange = () => {
    const id = $('custom-pick').value;
    if (id) run(() => displayCustom(id), '设备正在播放这段动画');
  };
  $('studio-save').onclick = () => run(() => saveProject(false, false), '作品已保存到 TF 卡');
  $('studio-save-as').onclick = () => run(() => saveProject(true, false), '已另存为新作品');
  $('studio-cast').onclick = () => run(() => saveProject(false, true), '已保存并在设备上播放');

  $('studio-import').onclick = () => $('studio-png').click();
  $('studio-png').onchange = (event) => {
    const files = [...event.target.files].sort((a, b) =>
      a.name.localeCompare(b.name, undefined, { numeric: true }),
    );
    event.target.value = '';
    if (!files.length || (dirty && !confirm('导入会替换当前画稿。继续吗？'))) return;
    run(async () => {
      if (files.length > 60) throw new Error('一次最多导入 60 张 PNG');
      const [width, height] = dimensions(project.kind);
      const stage = document.createElement('canvas');
      stage.width = width;
      stage.height = height;
      const context = stage.getContext('2d', { willReadFrequently: true });
      const images = [],
        colorFrequency = new Map();
      for (const [i, file] of files.entries()) {
        if (!/\.png$/i.test(file.name) || file.size > 8 * 1024 * 1024)
          throw new Error('请选择每张 8 MB 以内的 PNG');
        const head = new Uint8Array(await file.slice(0, 24).arrayBuffer());
        if (head.length < 24 || ![137, 80, 78, 71, 13, 10, 26, 10].every((v, j) => head[j] === v)) {
          throw new Error('文件内容缺少 PNG 文件头');
        }
        const w = view(head).getUint32(16),
          h = view(head).getUint32(20);
        if (!w || !h || w > 4096 || h > 4096 || w * h > 4194304) throw new Error('PNG 尺寸过大');
        const bitmap = await createImageBitmap(file);
        const scale = Math.min(width / bitmap.width, height / bitmap.height);
        const dw = Math.max(1, Math.round(scale * bitmap.width)),
          dh = Math.max(1, Math.round(scale * bitmap.height));
        context.clearRect(0, 0, width, height);
        context.drawImage(bitmap, Math.floor((width - dw) / 2), Math.floor((height - dh) / 2), dw, dh);
        bitmap.close();
        const rgb = context.getImageData(0, 0, width, height).data;
        const pixels = new Int32Array(width * height).fill(-1);
        for (let p = 0; p < pixels.length; p++) {
          const off = p * 4;
          if (rgb[off + 3] < 96) continue;
          const code = ((rgb[off] >> 3) << 10) | ((rgb[off + 1] >> 3) << 5) | (rgb[off + 2] >> 3);
          pixels[p] = code;
          colorFrequency.set(code, (colorFrequency.get(code) || 0) + 1);
        }
        images.push(pixels);
        progress(i + 1, files.length);
      }
      const rgb = (code) => [code >> 10, (code >> 5) & 31, code & 31].map((v) => Math.round((v * 255) / 31));
      const indexedColors = [...colorFrequency]
        .sort((a, b) => b[1] - a[1])
        .slice(0, 15)
        .map(([code]) => rgb(code));
      const palette = bytes(PALETTE_BYTES);
      indexedColors.forEach((value, i) => palette.set(value, (i + 1) * 3));
      const mapped = new Map([[-1, 0]]);
      for (const code of colorFrequency.keys()) {
        const match = rgb(code);
        let closest = 0,
          best = Infinity;
        indexedColors.forEach((value, i) => {
          const distance = value.reduce((sum, channel, j) => sum + (channel - match[j]) ** 2, 0);
          if (distance < best) {
            best = distance;
            closest = i + 1;
          }
        });
        mapped.set(code, closest);
      }
      project.frames = images.map((pixels) => Uint8Array.from(pixels, (code) => mapped.get(code)));
      project.palette = palette;
      project.title = $('studio-name').value;
      history = [];
      dirty = true;
      frame = 0;
      stopPreview();
      loadFields();
    }, '已按文件名顺序导入各帧，可逐帧手绘');
  };

  $('studio-example').onclick = () => {
    if (dirty && !confirm('载入示例会替换当前画稿。继续吗？')) return;
    newProject();
    project.title = '棱镜烟花';
    project.speed = 10;
    project.frames = Array.from({ length: 30 }, (_, i) => {
      const pixels = blank('a');
      const dot = (x, y, ink) => {
        if (x >= 0 && x < 60 && y >= 0 && y < 60) pixels[y * 60 + x] = ink;
      };
      for (const [j, center, top, tint] of [
        [0, 21, 21, 10],
        [4, 40, 28, 7],
        [9, 32, 15, 3],
      ]) {
        const age = i - j;
        if (age < 0 || age > 20) continue;
        if (age < 6) {
          dot(center, (55 - (age * (55 - top)) / 5) | 0, 10);
          dot(center, (57 - (age * (55 - top)) / 5) | 0, 9);
          continue;
        }
        for (let ray = 0; ray < 17; ray++) {
          if (age >= 17 && ray % 3 === age % 3) continue;
          const angle = (ray * Math.PI * 2) / 17 + j / 3;
          const r = (age - 5) * (0.6 + (ray % 5) / 5);
          const x = Math.round(center + Math.cos(angle) * r);
          const y = Math.round(top + Math.sin(angle) * r + (age - 6) ** 2 / 40);
          dot(x, y, age < 12 && ray % 3 === 0 ? 2 : tint);
          if (age < 14) dot(x, y + 1, tint);
        }
      }
      return pixels;
    });
    dirty = true;
    loadFields();
    $('studio-preview').click();
  };

  function selectedItem(select) {
    const entry = items.find((it) => it.id === $(select).value);
    if (!entry) throw new Error('请先选一个作品');
    return entry;
  }

  $('library-items').onchange = updateTargets;
  $('library-apply').onclick = () =>
    run(async () => {
      const { id } = selectedItem('library-items'),
        target = Number($('library-target').value);
      await sendSettings();
      if (id[0] === 't') {
        await window.prismLandscapes?.flush();
        await rpc(keyPacket(7, id));
        await action(4);
        await readInfo();
        await connect();
      } else if (target === 0) await displayCustom(id);
      else {
        await bind(target, id);
        if (target === 9) await readInfo();
      }
      updateLists();
    }, '已应用所选作品');
  $('library-clear').onclick = () =>
    run(async () => {
      if (bindings[Number($('library-target').value)]) await bind(Number($('library-target').value), '');
      await readInfo();
    }, '已取消应用');
  $('library-remove').onclick = () => {
    const entry = items.find((it) => it.id === $('library-items').value);
    if (!entry || !confirm(`从 TF 卡删除「${entry.title}」？引用它的主题或节目可能需要重新设置。`)) return;
    run(async () => {
      await rpc(keyPacket(4, entry.id));
      if (project.id === entry.id) {
        project.id = '';
        dirty = true;
      }
      if (show.id === entry.id) show.id = '';
      await readIndex();
    }, '已删除');
  };
  $('library-edit').onclick = () =>
    run(async () => {
      const entry = selectedItem('library-items');
      if (entry.id[0] !== 'p' && dirty && !confirm('当前画稿尚未保存，仍要打开其他作品吗？')) return;
      const data = await readItem(entry);
      if (entry.id[0] === 'p') loadShow(entry, data);
      else loadAnimation(entry.id, data);
    });

  function stillSprite(title, raw) {
    return animationBytes({
      kind: 's',
      title,
      speed: 1,
      palette: raw.slice(0, PALETTE_BYTES),
      frames: [raw.slice(PALETTE_BYTES)],
    });
  }

  $('library-capture').onclick = () => {
    const value = prompt('给上方 24 × 16 像素画稿取一个名字');
    if (!value) return;
    run(async () => {
      const id = newId('s');
      await writeItem(id, stillSprite(value, draft().bytes));
      await readIndex();
      $('library-items').value = id;
      updateTargets();
    }, '现有画稿已加入素材库');
  };

  async function nativeSprites() {
    const sprites = [];
    for (let i = 0; i < 6; i++) {
      const result = await request(spritePath(i));
      sprites.push(new Uint8Array(await result.arrayBuffer()));
    }
    return sprites;
  }

  $('theme-save').onclick = () =>
    run(async () => {
      const title = named($('theme-name').value),
        configuration = settingsValues();
      if (configuration[7] === 5)
        throw new Error('全屏作品请直接保存为自定义场景。主题可保存内置场景及贴图。');
      const landscape = window.prismLandscapes?.optionsFor(configuration[7]);
      const object = spriteObjects.find((entry) => entry.scene === configuration[7] && entry.target >= 10);
      const captureObject = supportsStaticSprites && object;
      const baseSize = HEADER + 12 + 8 * KEY;
      const output = header('t', title, 0, 0, baseSize + (landscape ? KEY + 16 : captureObject ? KEY : 0));
      output.set(configuration, HEADER);
      const stills = await nativeSprites();
      for (let i = 1; i <= 8; i++) {
        let id = bindings[i];
        const sprite =
          stills[i - 1] || (i === 7 && supportsStaticSprites && !id ? await requestObject(i) : null);
        if (!id && sprite && sprite.subarray(PALETTE_BYTES).some(Boolean)) {
          id = newId('s');
          await writeItem(id, stillSprite(`主题-${targets[i]}`, sprite), false);
        }
        if (id) output.set(utf8.encode(id), HEADER + 12 + (i - 1) * KEY);
      }
      if (landscape || captureObject) {
        output[39] = landscape ? 1 : 2;
        let id = object ? bindings[object.target] : '';
        if (!id && captureObject) {
          id = newId('s');
          await writeItem(id, stillSprite(`主题-${object.name}`, await requestObject(object.target)), false);
        }
        if (id) output.set(utf8.encode(id), baseSize);
        if (landscape) output.set(landscape, baseSize + KEY);
      }
      const id = newId('t');
      await writeItem(id, output);
      await readIndex();
      $('library-items').value = id;
      updateTargets();
    }, '主题已保存，可从素材库一键应用');

  const actionsByScene = [
    [1, 2],
    [7],
    [9],
    [10],
    [11, 12, 13],
    [],
    [14],
    [15],
    [15],
    [15],
    [15],
    [15],
    [15],
    [],
  ];
  const landscapeActions = ['放流星', '点亮水母', '加开一班', '照亮海面', '拨动涟漪', '放彗星'];
  const weatherNames = {
    1: ['朝阳', '日落', '夜晚', '白天', '雨天'],
    2: ['', '落日', '夜晚', '白天', '雨天'],
    3: ['落日', '雾霾', '晴天', '朝阳', '雨天'],
  };
  const weatherField = { 1: 8, 2: 10, 3: 11 };

  function describe(settings, id) {
    const scene = settings[7],
      kind = labels[scene];
    if (scene === 5) return `自定义 · ${items.find((it) => it.id === id)?.title || '未找到作品'}`;
    return kind + (weatherNames[scene] ? ` · ${weatherNames[scene][settings[weatherField[scene]]]}` : '');
  }

  function showSteps() {
    const list = $('show-steps');
    list.replaceChildren();
    show.steps.forEach((step, index) => {
      const li = document.createElement('li');
      li.className = 'studio-row';
      li.append(describe(step.settings, step.animation));
      const duration = document.createElement('input');
      duration.type = 'number';
      duration.min = 1;
      duration.max = 3600;
      duration.value = step.seconds;
      duration.setAttribute('aria-label', '持续秒数');
      duration.onchange = () => {
        duration.value = step.seconds = bounds(duration.value, 1, 3600);
      };
      const trigger = document.createElement('select'),
        scene = step.settings[7];
      const actions =
        (scene === 1 && step.settings[8] !== 2) || (scene === 2 && step.settings[10] !== 2)
          ? []
          : actionsByScene[scene];
      trigger.setAttribute('aria-label', '开场动作');
      fillSelect(
        trigger,
        [
          ['0', '仅展示'],
          ...actions.map((code) => [String(code), code === 15 ? landscapeActions[scene - 7] : codes[code]]),
        ],
        String(step.action),
      );
      trigger.onchange = () => {
        step.action = Number(trigger.value);
      };
      const remove = document.createElement('button'),
        up = document.createElement('button'),
        down = document.createElement('button');
      up.type = down.type = remove.type = 'button';
      up.textContent = '上移';
      down.textContent = '下移';
      remove.textContent = '移除';
      up.disabled = index === 0;
      down.disabled = index + 1 === show.steps.length;
      const move = (target) => {
        [show.steps[index], show.steps[target]] = [show.steps[target], show.steps[index]];
        showSteps();
      };
      up.onclick = () => move(index - 1);
      down.onclick = () => move(index + 1);
      remove.onclick = () => {
        show.steps.splice(index, 1);
        showSteps();
      };
      li.append(duration, '秒', trigger, up, down, remove);
      list.append(li);
    });
  }

  function loadShow(entry, data) {
    const start = read16(data, HEADER);
    const steps = Array.from({ length: data[38] }, (_, i) => {
      const pos = HEADER + 2 + i * 23;
      return {
        seconds: read16(data, pos),
        action: data[pos + 2],
        settings: data.slice(pos + 3, pos + 15),
        animation: field(data, pos + 15, KEY),
      };
    });
    show = { id: entry.id, steps };
    $('show-items').value = entry.id;
    $('show-name').value = entry.title;
    $('show-time').value =
      start === 65535
        ? ''
        : [Math.floor(start / 60), start % 60].map((value) => String(value).padStart(2, '0')).join(':');
    showSteps();
    activateTab('show');
  }

  $('show-add').onclick = () => {
    if (show.steps.length === 16) {
      notice('一个节目最多 16 段', true);
      return;
    }
    const settings = settingsValues(),
      animation = settings[7] === 5 ? bindings[0] : '';
    if (settings[7] === 5 && !animation) {
      notice('请先选择一个自定义作品', true);
      return;
    }
    show.steps.push({ seconds: 12, action: 0, settings, animation });
    showSteps();
  };
  $('show-new').onclick = () => {
    if (show.steps.length && !confirm('清空当前编辑中的节目单并新建？')) return;
    show = { id: '', steps: [] };
    $('show-items').value = $('show-time').value = $('show-name').value = '';
    showSteps();
  };
  $('show-load').onclick = () =>
    run(async () => {
      const entry = selectedItem('show-items');
      loadShow(entry, await readItem(entry));
    });
  $('show-save').onclick = () =>
    run(async () => {
      if (!show.steps.length) throw new Error('请先加入一个场景');
      const output = header(
        'p',
        $('show-name').value,
        0,
        show.steps.length,
        HEADER + 2 + show.steps.length * 23,
      );
      const time = $('show-time').value.split(':').map(Number);
      write16(output, HEADER, time.length === 2 ? time[0] * 60 + time[1] : 65535);
      show.steps.forEach((step, i) => {
        const offset = HEADER + 2 + i * 23;
        write16(output, offset, step.seconds);
        output[offset + 2] = step.action;
        output.set(step.settings, offset + 3);
        if (step.animation) output.set(utf8.encode(step.animation), offset + 15);
      });
      show.id ||= newId('p');
      await writeItem(show.id, output);
      await readIndex();
      $('show-items').value = show.id;
    }, '节目单已保存到 TF 卡');
  $('show-play').onclick = () =>
    run(async () => {
      await syncClock();
      await bind(9, selectedItem('show-items').id);
      await readInfo();
    }, '节目已启用。定时节目会在设置的时间开演。');
  $('show-stop').onclick = () =>
    run(async () => {
      await bind(9, '');
      await readInfo();
    }, '已停止节目');

  function localDay(date) {
    return [date.getFullYear(), date.getMonth() + 1, date.getDate()]
      .map((value) => String(value).padStart(2, '0'))
      .join('-');
  }

  function base64(data) {
    let result = '';
    for (let i = 0; i < data.length; i += 4096) result += String.fromCharCode(...data.subarray(i, i + 4096));
    return btoa(result);
  }

  function unbase64(value) {
    return Uint8Array.from(atob(value), (letter) => letter.charCodeAt(0));
  }

  function validateItem(id, data) {
    if (
      !itemKey.test(id) ||
      data.length < HEADER ||
      field(data, 0, 4) !== 'PFS1' ||
      !field(data, 4, TITLE) ||
      data[35] ||
      data[36] !== id.charCodeAt(0)
    )
      return false;
    if (id[0] === 'a' || id[0] === 's') {
      if (data[37] < 1 || data[37] > 12 || data[38] < 1 || data[38] > 60) return false;
      const [width, height] = dimensions(id[0]);
      return data.length === HEADER + PALETTE_BYTES + (data[38] * width * height) / 2;
    }
    if (id[0] === 't') {
      const sizes = [HEADER + 76, HEADER + 76 + KEY + 16, HEADER + 76 + KEY];
      return data.length === sizes[data[39]];
    }
    return data[38] >= 1 && data[38] <= 16 && data.length === HEADER + 2 + data[38] * 23;
  }

  $('studio-export').onclick = () =>
    run(async () => {
      await readInfo();
      await readIndex();
      const snapshot = {
        format: 'PrismFish TF 1',
        settings: [...settingsValues()],
        bindings: [...bindings],
        sprites: (await nativeSprites()).map(base64),
        items: [],
      };
      if (supportsFireworks) snapshot.fireworks = [...fireworkValues()];
      if (supportsStaticSprites) {
        snapshot.objectSprites = [];
        for (const { target } of spriteObjects.slice(6)) {
          const pixels = await requestObject(target);
          if (pixels.subarray(PALETTE_BYTES).some(Boolean))
            snapshot.objectSprites.push([target, base64(pixels)]);
        }
      }
      const landscapes = window.prismLandscapes?.all();
      if (landscapes) snapshot.landscapes = landscapes;
      for (const [i, entry] of items.entries()) {
        $('studio-status').textContent = `正在导出 ${i + 1} / ${items.length} · ${entry.title}`;
        snapshot.items.push([entry.id, base64(await readItem(entry))]);
      }
      const url = URL.createObjectURL(new Blob([JSON.stringify(snapshot)], { type: 'application/json' }));
      const link = document.createElement('a');
      link.href = url;
      link.download = `prismfish-${localDay(new Date())}.prismfish`;
      link.click();
      setTimeout(() => URL.revokeObjectURL(url), 10000);
    }, '备份已生成');

  $('studio-backup-file').onchange = (event) => {
    const file = event.target.files[0];
    event.target.value = '';
    if (!file || !confirm('恢复会覆盖备份里与卡上同编号的作品，以及当前场景设置和原贴图槽位。继续吗？'))
      return;
    run(async () => {
      const backup = JSON.parse(await file.text());
      const validByte = (value) => Number.isInteger(value) && value >= 0 && value <= 255;
      const settings = backup.settings;
      const hasNewScenes = Boolean(window.prismLandscapes?.all());
      if (
        backup.format !== 'PrismFish TF 1' ||
        settings?.length !== 12 ||
        !settings.every(validByte) ||
        settings[0] > 18 ||
        settings[1] > 100 ||
        settings[2] > 4 ||
        settings[3] < 5 ||
        settings[3] > 100 ||
        settings[4] > 3 ||
        settings[5] > 1 ||
        settings[6] > 1 ||
        settings[7] > (supportsCommunity ? 13 : hasNewScenes ? 12 : supportsFireworks ? 6 : 5) ||
        settings[8] > 4 ||
        settings[9] > 1 ||
        settings[10] < (supportsDayCycle ? 0 : 1) ||
        settings[10] > 4 ||
        settings[11] > (supportsDayCycle ? 5 : 4) ||
        !Array.isArray(backup.bindings) ||
        ![10, 15, bindings.length].includes(backup.bindings.length) ||
        backup.bindings.length > bindings.length ||
        !Array.isArray(backup.items) ||
        !Array.isArray(backup.sprites) ||
        backup.sprites.length !== 6
      ) {
        throw new Error('文件没有有效的鱼缸备份结构');
      }
      const fireworkOptions = backup.fireworks;
      if (
        fireworkOptions !== undefined &&
        (!Array.isArray(fireworkOptions) ||
          fireworkOptions.length !== 8 ||
          !fireworkOptions.every(validByte) ||
          fireworkOptions[0] > (supportsScenery ? 6 : 5) ||
          fireworkOptions[1] > (supportsScenery ? 7 : 6) ||
          fireworkOptions[2] < 1 ||
          fireworkOptions[2] > 5 ||
          fireworkOptions[3] < 1 ||
          fireworkOptions[3] > 5 ||
          fireworkOptions[4] > 15)
      )
        throw new Error('备份内的烟花参数无效');
      if (
        backup.landscapes !== undefined &&
        (!hasNewScenes ||
          !Array.isArray(backup.landscapes) ||
          backup.landscapes.length !== 6 ||
          !backup.landscapes.every((value, i) => window.prismLandscapes.valid(value, i + 7)))
      ) {
        throw new Error('备份内的新场景参数无效');
      }
      const ids = new Set();
      const objects = backup.items.map(([id, encoded]) => {
        const data = unbase64(encoded);
        if (ids.has(id) || !validateItem(id, data)) throw new Error('备份内含重复或无效作品');
        ids.add(id);
        return { id, data };
      });
      backup.bindings.forEach((id, i) => {
        if (id === '') return;
        const kind = i === 9 ? 'p' : i === 0 || i === 8 ? 'a' : 's';
        if (!ids.has(id) || id[0] !== kind) throw new Error('备份缺少已应用的作品');
      });
      const sprites = backup.sprites.map(unbase64);
      if (sprites.some((raw) => raw.length !== 432 || raw.subarray(48).some((ink) => ink > 15))) {
        throw new Error('备份包含损坏的贴图');
      }
      const localSlots = new Map();
      if (backup.objectSprites !== undefined) {
        if (!supportsStaticSprites || !Array.isArray(backup.objectSprites))
          throw new Error('备份中的物品贴图不受当前固件支持');
        for (const [target, encoded] of backup.objectSprites) {
          const raw = unbase64(encoded);
          if (
            !spriteObjects.slice(6).some((object) => object.target === target) ||
            localSlots.has(target) ||
            raw.length !== 432 ||
            raw.subarray(48).some((ink) => ink > 15)
          )
            throw new Error('备份中的物品贴图无效');
          localSlots.set(target, raw);
        }
      }
      if (bindings[9]) await bind(9, '');
      for (const [i, object] of objects.entries()) {
        $('studio-status').textContent = `正在恢复 ${i + 1} / ${objects.length}`;
        await writeItem(object.id, object.data);
      }
      for (const [i, raw] of sprites.entries()) await request(spritePath(i), 'PUT', raw);
      if (backup.objectSprites) {
        for (const { target } of spriteObjects.slice(6)) {
          await requestObject(target, localSlots.get(target) || bytes(432));
          bindings[target] = '';
        }
      }
      for (let i = 0; i < backup.bindings.length; i++) {
        if (bindings[i] !== backup.bindings[i]) await bind(i, backup.bindings[i]);
      }
      await sendValues(Uint8Array.from(backup.settings));
      if (supportsFireworks && fireworkOptions) {
        await request('/api/fireworks', 'PUT', Uint8Array.from(fireworkOptions));
      }
      if (backup.landscapes) {
        for (const [i, options] of backup.landscapes.entries()) {
          await request('/api/landscapes', 'PUT', Uint8Array.of(7 + i, ...options));
        }
      }
      await action(4);
      await readIndex();
      await readInfo();
      await connect();
    }, '备份已恢复到设备');
  };

  newProject();
  window.studioConnection(supportsStudio, online);
  if (typeof document.querySelector === 'function') window.studioSceneChanged(Number($('scene').value));
})();

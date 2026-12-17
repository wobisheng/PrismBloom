'use strict';

(() => {
  const firstScene = 7,
    lastScene = 12;
  const panel = $('play-landscapes'),
    board = $('landscape-map'),
    status = $('landscape-status');
  const primary = $('landscape-primary'),
    secondary = $('landscape-secondary');
  const timeControl = $('landscape-time-control'),
    time = $('landscape-time'),
    sunsetOption = $('landscape-sunset');
  const dawnOption = $('landscape-dawn');
  const descriptions = [
    {
      sliders: [
        '翻卷速度',
        '极光层数',
        '飘带宽度',
        '极光亮度',
        '流星间隔',
        '星星密度',
        '湖面反光',
        '流星速度',
      ],
      count: [1, 6],
      style: ['交叠飘带', '平行飘带', '起伏极光'],
      flags: ['雪山', '湖面倒影'],
      colors: ['极光主色', '极光副色'],
      map: '点击天空或拖画流星轨迹',
      primary: '增强极光',
    },
    {
      sliders: [
        '游动速度',
        '水母数量',
        '伞盖大小',
        '发光强度',
        '自动召集间隔',
        '触须长度',
        '触须数量',
        '舒展速度',
      ],
      count: [0, 8],
      style: ['圆伞', '高伞', '花边伞'],
      flags: ['水草', '悬浮微光'],
      colors: ['伞盖颜色', '触须颜色'],
      map: '点亮附近的水母',
      primary: '跟随光点',
      toggle: true,
    },
    {
      sliders: [
        '巡航速度',
        '车厢节数',
        '车厢长度',
        '窗灯亮度',
        '发车间隔',
        '桥拱数量',
        '楼群密度',
        '减速响应',
      ],
      count: [1, 9],
      style: ['复古客车', '圆顶列车', '平顶电车'],
      flags: ['月牙', '车灯倒影'],
      colors: ['车身颜色', '窗灯颜色'],
      primary: '切换到红灯',
      secondary: '加开一班',
      toggle: true,
    },
    {
      sliders: [
        '扫动速度',
        '帆船数量',
        '灯束宽度',
        '灯束亮度',
        '浪组间隔',
        '海浪高度',
        '灯束距离',
        '帆船速度',
      ],
      count: [0, 5],
      style: ['条纹塔', '直身塔', '石塔'],
      flags: ['自动扫海', '灯塔倒影'],
      colors: ['灯光颜色', '海浪颜色'],
      map: '点击海面指定灯束方向',
      primary: '关灯',
      toggle: true,
    },
    {
      sliders: [
        '落叶速度',
        '落叶密度',
        '叶片大小',
        '庭灯亮度',
        '自动阵风间隔',
        '涟漪大小',
        '阵风强度',
        '风向',
      ],
      count: [0, 12],
      style: ['混色树叶', '红枫', '金黄银杏'],
      flags: ['树冠', '庭灯'],
      colors: ['叶片颜色', '庭灯颜色'],
      map: '点击池面荡开涟漪',
      primary: '按住起风',
      hold: true,
    },
    {
      sliders: [
        '飞行速度',
        '星空密度',
        '行星大小',
        '尾流亮度',
        '彗星间隔',
        '行星环倾角',
        '尾流长度',
        '彗星速度',
      ],
      count: [0, 12],
      style: ['细云带', '宽云带', '宽间隔云带'],
      flags: ['行星环', '飞船自动绕行'],
      colors: ['行星颜色', '飞船尾流'],
      map: '点两处画航线，双击加速',
      primary: '飞船加速',
    },
  ];
  const fields = [0, 1, 2, 3, 4, 5, 8, 9];
  let configs,
    scenery = false,
    sunsets = false,
    newTimes = false;
  let scene = 0,
    rendered = 0,
    connected = false,
    tapped,
    anchor,
    pendingTap,
    wind = false;
  let timer,
    gustTimer,
    pending = Promise.resolve(),
    pendingAction = Promise.resolve();
  const edits = new Map(),
    toggles = new Map();

  function report(message = '') {
    status.hidden = !message;
    status.textContent = message;
  }

  function valid(options, activeScene) {
    const flags = options?.[7];
    const timeLimit =
      activeScene >= 9 && activeScene <= 11
        ? newTimes
          ? 15
          : sunsets && activeScene <= 10
            ? 11
            : scenery
              ? 7
              : 3
        : 3;
    const flagsValid =
      scenery && activeScene === 12 ? ((flags >> 2) & 3) <= 2 && flags >> 4 <= 8 : flags <= timeLimit;
    return (
      Array.isArray(options) &&
      options.length === 16 &&
      options.every((n) => Number.isInteger(n) && n >= 0 && n <= 255) &&
      [0, 2, 3].every((i) => options[i] >= 1 && options[i] <= 8) &&
      options[1] <= 12 &&
      options[4] <= 15 &&
      options[5] <= 8 &&
      options[6] <= 2 &&
      flagsValid &&
      options[8] <= 8 &&
      options[9] <= 8
    );
  }

  function load(data, supports = false, supportsSunset = false, supportsNewTimes = false) {
    scenery = supports;
    sunsets = supportsSunset;
    newTimes = supportsNewTimes;
    if (Array.isArray(data) && data.length === 6 && data.every((value, i) => valid(value, firstScene + i))) {
      configs = data.map((options, i) => [...(edits.get(firstScene + i) || options)]);
      rendered = 0;
    } else {
      configs = undefined;
    }
  }

  function optionsFor(value = scene) {
    const options = configs?.[value - firstScene];
    return options ? [...options] : undefined;
  }

  function all() {
    return configs?.map((options) => [...options]);
  }

  function label(name, input) {
    const wrapper = document.createElement('label');
    wrapper.append(name, input);
    return wrapper;
  }

  function valueText(index, value) {
    if (index === 4) return value ? `${value} 秒` : '仅手动';
    if (index === 9 && scene === 11)
      return value === 4 ? '无风向偏移' : value < 4 ? `向左 ${4 - value}` : `向右 ${value - 4}`;
    return String(value);
  }

  function render() {
    const definition = descriptions[scene - firstScene],
      values = configs[scene - firstScene];
    if (!definition || !values) return;
    const root = $('landscape-options'),
      choices = document.createElement('div');
    choices.className = 'selects';
    const kind = document.createElement('select');
    kind.replaceChildren(...definition.style.map((name, i) => new Option(name, String(i))));
    kind.value = String(values[6]);
    kind.onchange = () => setValue(6, Number(kind.value));
    choices.append(label('样式', kind));
    if (scenery && scene === 12) {
      const planets = document.createElement('select');
      planets.replaceChildren(
        ...['关闭', '远月', '远月和环星'].map((name, i) => new Option(name, String(i))),
      );
      planets.value = String((values[7] >> 2) & 3);
      planets.onchange = () => setValue(7, (values[7] & ~12) | (Number(planets.value) << 2));
      choices.append(label('背景星球', planets));
      const brightness = document.createElement('select');
      brightness.replaceChildren(
        ...Array.from({ length: 8 }, (_, i) => new Option(String(i + 1), String(i + 1))),
      );
      brightness.value = String(values[7] >> 4 || 5);
      brightness.onchange = () => setValue(7, (values[7] & 15) | (Number(brightness.value) << 4));
      choices.append(label('主星球亮度', brightness));
    }
    for (let i = 0; i < 2; i++) {
      const start = 10 + i * 3,
        input = document.createElement('input');
      input.type = 'color';
      input.value =
        '#' +
        values
          .slice(start, start + 3)
          .map((n) => n.toString(16).padStart(2, '0'))
          .join('');
      input.oninput = () => {
        values.splice(start, 3, ...fromHex(input.value));
        mark();
      };
      choices.append(label(definition.colors[i], input));
    }
    const flags = document.createElement('div');
    flags.className = 'checks';
    definition.flags.forEach((name, i) => {
      const input = document.createElement('input');
      input.type = 'checkbox';
      input.checked = Boolean(values[7] & (1 << i));
      input.onchange = () => setValue(7, input.checked ? values[7] | (1 << i) : values[7] & ~(1 << i));
      const wrapper = document.createElement('label');
      wrapper.className = 'check';
      wrapper.append(input, name);
      flags.append(wrapper);
    });
    root.replaceChildren(choices, flags);
    fields.forEach((index, i) => {
      const input = document.createElement('input'),
        output = document.createElement('output');
      input.type = 'range';
      const bounds =
        index === 1 ? definition.count : index === 4 ? [0, 15] : [0, 2, 3].includes(index) ? [1, 8] : [0, 8];
      input.min = String(bounds[0]);
      input.max = String(bounds[1]);
      input.value = String(values[index]);
      output.value = valueText(index, values[index]);
      const heading = document.createElement('span'),
        wrapper = document.createElement('label');
      heading.append(definition.sliders[i], output);
      wrapper.className = 'slider';
      wrapper.append(heading, input);
      input.oninput = () => {
        setValue(index, Number(input.value));
        output.value = valueText(index, Number(input.value));
      };
      root.append(wrapper);
    });
    board.hidden = !definition.map;
    board.textContent = definition.map || '';
    secondary.hidden = !definition.secondary;
    secondary.textContent = definition.secondary || '';
    updateActionLabel();
    rendered = scene;
  }

  function updateActionLabel() {
    const definition = descriptions[scene - firstScene];
    if (!definition) return;
    const checked = Boolean(toggles.get(scene));
    primary.textContent =
      checked && scene === 9 ? '切换到绿灯' : checked && scene === 10 ? '开灯' : definition.primary;
    if (definition.toggle || definition.hold)
      primary.setAttribute('aria-pressed', String(definition.hold ? wind : checked));
    else primary.removeAttribute('aria-pressed');
  }

  function update(activeScene, online, cycling = false) {
    connected = online;
    if (scene !== activeScene) {
      scene = activeScene;
      anchor = tapped = null;
      clearTimeout(pendingTap);
      clearInterval(gustTimer);
      toggles.clear();
      wind = false;
      report();
    }
    if (!online && wind) {
      clearInterval(gustTimer);
      wind = false;
      updateActionLabel();
    }
    panel.hidden = !scene;
    panel.disabled = !connected || !configs;
    if (scene && configs && rendered !== scene) render();
    const hasTime = Boolean(configs && scenery && scene >= 9 && scene <= 11);
    const hasSunset = hasTime && (newTimes || (sunsets && scene <= 10));
    timeControl.hidden = !hasTime;
    sunsetOption.hidden = sunsetOption.disabled = !hasSunset;
    dawnOption.hidden = dawnOption.disabled = !hasTime || !newTimes;
    time.disabled = !connected || !hasTime || cycling;
    if (hasTime) time.value = String(configs[scene - firstScene][7] & 12);
    return hasTime;
  }

  time.onchange = () => setValue(7, (configs[scene - firstScene][7] & ~12) | Number(time.value));

  function setValue(index, value) {
    configs[scene - firstScene][index] = value;
    mark();
  }

  function mark() {
    edits.set(scene, optionsFor());
    clearTimeout(timer);
    timer = setTimeout(() => flush().catch((error) => report(error.detail || '参数未送达')), 220);
  }

  function flush() {
    clearTimeout(timer);
    if (!edits.size) return pending;
    const queue = [...edits];
    edits.clear();
    const sent = pending.then(async () => {
      for (const [index, options] of queue) {
        await request('/api/landscapes', 'PUT', Uint8Array.of(index, ...options));
      }
    });
    pending = sent.catch(() => {});
    return sent;
  }

  function send(mode, points = [60, 48], where = scene) {
    if (!connected || !where) return Promise.resolve(false);
    const sent = pendingAction
      .then(async () => {
        await sendSettings();
        await flush();
        await request('/api/action', 'POST', Uint8Array.of(15, where, mode, ...points));
        return true;
      })
      .catch((error) => {
        report(error.detail || '互动指令未送达，请确认设备在线');
        return false;
      });
    pendingAction = sent;
    return sent;
  }

  function route(point) {
    if (anchor) {
      send(3, [...anchor, ...point]);
      anchor = null;
      report('航线已选定');
    } else {
      anchor = point;
      report('已选起点，请点终点');
    }
  }

  function mapGesture(start, end) {
    if (scene === 7 && Math.abs(start[0] - end[0]) + Math.abs(start[1] - end[1]) > 5) {
      send(3, [...start, ...end]);
    } else if (scene === 12) {
      if (tapped && Math.abs(tapped[0] - end[0]) + Math.abs(tapped[1] - end[1]) < 13) {
        clearTimeout(pendingTap);
        anchor = tapped = null;
        send(1, end);
        report('飞船加速');
      } else {
        if (tapped) {
          clearTimeout(pendingTap);
          route(tapped);
        }
        tapped = end;
        pendingTap = setTimeout(() => {
          route(tapped);
          tapped = null;
        }, 245);
      }
    } else send(0, end);
  }

  let drag;
  board.onpointerdown = (event) => {
    if (event.button !== 0 || drag) return;
    drag = { id: event.pointerId, start: playPoint(event, board) };
    board.setPointerCapture(event.pointerId);
  };
  board.onpointerup = (event) => {
    if (event.pointerId !== drag?.id) return;
    const from = drag.start;
    drag = null;
    mapGesture(from, playPoint(event, board));
  };
  board.onpointercancel = () => {
    drag = null;
  };
  board.onclick = (event) => {
    if (!event.detail) mapGesture([60, 48], [60, 48]);
  };
  primary.onclick = async () => {
    if (scene === 11) return;
    const where = scene;
    if (!(await send(1)) || scene !== where) return;
    if (descriptions[scene - firstScene].toggle) toggles.set(scene, !toggles.get(scene));
    updateActionLabel();
    if (scene === 8) report(toggles.get(scene) ? '水母正在跟随光点' : '已恢复自由游动');
    if (scene === 9) report(toggles.get(scene) ? '红灯 · 列车减速停靠' : '绿灯 · 列车放行');
  };
  secondary.onclick = () => send(2);
  function gust(pressed) {
    if (scene !== 11 || wind === pressed) return;
    wind = pressed;
    updateActionLabel();
    clearInterval(gustTimer);
    if (pressed) gustTimer = setInterval(() => send(1), 1800);
    send(pressed ? 1 : 2);
  }
  primary.onpointerdown = (event) => {
    if (scene !== 11 || event.button !== 0) return;
    primary.setPointerCapture(event.pointerId);
    gust(true);
  };
  for (const name of ['pointerup', 'pointercancel', 'lostpointercapture', 'blur']) {
    primary.addEventListener(name, () => gust(false));
  }
  primary.onkeydown = (event) => {
    if (scene === 11 && [' ', 'Enter'].includes(event.key)) {
      event.preventDefault();
      gust(true);
    }
  };
  primary.onkeyup = (event) => {
    if (scene === 11 && [' ', 'Enter'].includes(event.key)) {
      event.preventDefault();
      gust(false);
    }
  };

  window.prismLandscapes = { load, update, optionsFor, all, valid, flush };
  load(landscapeState, supportsScenery, supportsLandscapeSunset, supportsDayCycle);
  syncLabels();
})();

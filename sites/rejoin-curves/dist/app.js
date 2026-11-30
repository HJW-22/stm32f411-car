"use strict";

const COUNTS_PER_MPS = 7130.3;
const MAX_WHEEL_MPS = 12000 / COUNTS_PER_MPS;
const MAX_STEER_RATIO = 0.90;
const FULL_YAW_ERROR = 90;
const COLORS = ["#54e4ca", "#8aaeff", "#ffb17e"];
const clamp = (value, min, max) => Math.min(max, Math.max(min, value));
const signed = value => value > 0 ? "+" + value : String(value).replace("-", "−");

function wheelTargets(error, baseSpeed, avoidSpeed, wheelTrack) {
  const rawRatio = error / FULL_YAW_ERROR * avoidSpeed / baseSpeed;
  const ratio = clamp(rawRatio, -MAX_STEER_RATIO, MAX_STEER_RATIO);
  const speed = Math.min(baseSpeed, MAX_WHEEL_MPS / (1 + Math.abs(ratio)));
  const left = speed * (1 + ratio);
  const right = speed * (1 - ratio);
  const omega = (right - left) / wheelTrack;
  return {
    left, right, omega, speed,
    radius: omega === 0 ? Infinity : Math.abs(speed / omega),
    limited: rawRatio !== ratio || speed < baseSpeed
  };
}

function displacement(wheels, time) {
  const heading = wheels.omega * time;
  if (Math.abs(heading) < 1e-7) {
    return { lateral: 0, forward: wheels.speed * time, heading };
  }
  const radius = wheels.speed / wheels.omega;
  return {
    lateral: 2 * radius * Math.sin(heading / 2) ** 2,
    forward: radius * Math.sin(heading),
    heading
  };
}

const DEG = Math.PI / 180;

function readGray(pose, lineOffset, sensorLead) {
  let bits = 0;
  let count = 0;
  let total = 0;
  let weighted = 0;
  for (let channel = 0; channel < 8; channel++) {
    const positionRight = (channel - 3.5) * 0.008;
    const sensorLeft = pose.lateral + sensorLead * Math.sin(pose.heading) -
      positionRight * Math.cos(pose.heading);
    const onLine = Math.abs(sensorLeft - lineOffset) <= 0.010;
    const adc = onLine ? 3900 : 145;
    total += adc;
    weighted += adc * (channel - 3.5) / 3.5;
    if (onLine) {
      bits |= 1 << channel;
      count++;
    }
  }
  return { bits: count < 7 ? bits : 0, error: weighted / total };
}

function simulateRejoin(approachSpeed, avoidSpeed, wheelTrack, lineOffset, sensorLead, responseTime) {
  const dt = 0.01;
  const wheelResponse = 1 - Math.exp(-dt / responseTime);
  let pose = { lateral: 0, forward: 0, heading: 0 };
  let left = avoidSpeed;
  let right = avoidSpeed;
  let targets = { left, right };
  let pathLength = 0;
  let seenTicks = 0;
  let centeredTicks = 0;
  let lastSeen = -Infinity;
  let firstSeen, capture, handoff;
  const path = [pose];

  for (let step = 0; step <= 600; step++) {
    if (step % 2 === 0) {
      const { bits, error } = readGray(pose, lineOffset, sensorLead);
      if (seenTicks >= 2 ? (step - lastSeen) * dt > 0.0600001 : !bits) seenTicks = 0;
      if (bits) {
        firstSeen ??= pose;
        lastSeen = step;
        seenTicks = Math.min(2, seenTicks + 1);
      }
      centeredTicks = (bits & 0x18) && Math.abs(error) <= 0.20 ? centeredTicks + 1 : 0;
      if (seenTicks >= 2) capture ??= pose;
      if (centeredTicks >= 2) {
        handoff = pose;
        break;
      }
      if (step === 600 || pathLength >= 0.8) break;

      const capturing = seenTicks >= 2;
      const targetYaw = capturing
        ? clamp(bits ? -50 * error : 0, -40, 40)
        : clamp(3 * (50 - pose.heading / DEG), -75, 75);
      const yaw = (right - left) / wheelTrack / DEG;
      const speed = capturing ? Math.min(avoidSpeed, 0.25) : approachSpeed;
      targets = wheelTargets(yaw - targetYaw, speed, avoidSpeed, wheelTrack);
    }

    left += (targets.left - left) * wheelResponse;
    right += (targets.right - right) * wheelResponse;
    const travel = (left + right) / 2 * dt;
    const turn = (right - left) / wheelTrack * dt;
    const midHeading = pose.heading + turn / 2;
    pose = {
      lateral: pose.lateral + travel * Math.sin(midHeading),
      forward: pose.forward + travel * Math.cos(midHeading),
      heading: pose.heading + turn
    };
    pathLength += travel;
    path.push(pose);
  }
  return { path, firstSeen, capture, handoff, end: pose };
}

const el = id => document.getElementById(id);
const chart = el("plot");
const ctx = chart.getContext("2d");
const buttons = [...document.querySelectorAll("[data-mode]")];
const presets = [...document.querySelectorAll("[data-error]")];
const controls = ["error", "speed", "duration", "as", "width", "offset", "lead", "response"].map(el);
let mode = "rejoin";
let curves = [];
let duration = 0.45;
let lineOffset = 0.10;

function readNumber(id) {
  const input = el(id);
  const value = input.valueAsNumber;
  return Number.isFinite(value) ? clamp(value, Number(input.min), Number(input.max)) : Number(input.defaultValue);
}

function update() {
  const error = readNumber("error");
  const candidate = readNumber("speed");
  const avoidSpeed = readNumber("as");
  const wheelTrack = readNumber("width") / 1000;
  lineOffset = readNumber("offset") / 1000;
  duration = readNumber("duration");
  el("error-value").textContent = signed(error) + " °/s";
  el("speed-value").textContent = candidate.toFixed(2) + " m/s";
  el("duration-value").textContent = duration.toFixed(2) + " s";
  el("offset-value").textContent = mm(lineOffset);
  el("result-time").textContent = mode === "rejoin" ? "模型坐标从开始拐回算起" : "图中端点时间 " + duration.toFixed(2) + " s";
  el("error-field").hidden = mode === "rejoin";
  el("duration-field").hidden = mode === "rejoin";
  el("geometry-fields").hidden = mode !== "rejoin";
  buttons.forEach(button => button.setAttribute("aria-pressed", String(button.dataset.mode === mode)));
  presets.forEach(button => button.setAttribute("aria-pressed", String(Number(button.dataset.error) === error)));

  if (mode === "rejoin") {
    curves = [avoidSpeed, candidate].map((speed, index) => ({
      label: (index === 0 ? "绕行基准 " : "速度对照 ") + speed.toFixed(2) + " m/s",
      color: COLORS[index],
      trace: simulateRejoin(speed, avoidSpeed, wheelTrack, lineOffset,
        readNumber("lead") / 1000, readNumber("response") / 1000)
    }));
    fillResults();
    draw();
    return;
  }

  const errorSign = Math.sign(error) || -1;
  const comparisonErrors = [30, 75, 0].map(value => value * errorSign).filter(value => value !== error);
  const scenarios = mode === "speed"
    ? [
      { label: "绕行基准 " + avoidSpeed.toFixed(2), speed: avoidSpeed, error },
      { label: "速度对照 " + candidate.toFixed(2), speed: candidate, error },
      { label: "见线限速 " + Math.min(avoidSpeed, 0.25).toFixed(2), speed: Math.min(avoidSpeed, 0.25), error }
    ]
    : [error, ...comparisonErrors.slice(0, 2)].map(value => ({
      label: signed(value) + " °/s", speed: candidate, error: value
    }));
  curves = scenarios.map((scenario, index) => ({
    ...scenario,
    color: COLORS[index],
    wheels: wheelTargets(scenario.error, scenario.speed, avoidSpeed, wheelTrack)
  }));
  fillResults();
  draw();
}

function swatch(curve) {
  const mark = document.createElement("i");
  mark.className = "swatch";
  mark.style.setProperty("--curve", curve.color);
  mark.setAttribute("aria-hidden", "true");
  return mark;
}

function mm(value) {
  return Math.round(value * 1000) + " mm";
}

function forwardAtFifty(curve) {
  return curve.wheels.radius * Math.sin(50 * Math.PI / 180);
}

function fillResults() {
  const isRejoin = mode === "rejoin";
  const labels = curves.map(curve => {
    const label = document.createElement("span");
    label.append(swatch(curve), curve.label + (mode === "speed" ? " m/s" : ""));
    return label;
  });
  if (isRejoin) {
    const guide = document.createElement("span");
    guide.append(swatch({ color: "#8397a8" }), "理想接线示意");
    const markers = document.createElement("span");
    markers.className = "marker-notes";
    markers.textContent = "○ 首次见线　□ 开始收角　● 巡线接手　× 搜线到限";
    labels.push(guide, markers);
  }
  el("legend").replaceChildren(...labels);
  const headings = isRejoin ? ["曲线", "首次见线前进", "收角前进", "交权前进", "交权时车头"] :
    ["曲线", "左 / 右轮 m/s", "转弯半径", "前进 / 横移", "转 50° 时前进"];
  el("columns").replaceChildren(...headings.map(text => {
    const th = document.createElement("th");
    th.scope = "col";
    th.textContent = text;
    return th;
  }));
  const rows = curves.map(curve => {
    const row = document.createElement("tr");
    const label = document.createElement("th");
    label.scope = "row";
    label.className = "scenario";
    label.append(swatch(curve), curve.label);
    row.append(label);
    let values;
    if (isRejoin) {
      const { firstSeen, capture, handoff } = curve.trace;
      values = [
        firstSeen ? mm(firstSeen.forward) : "未见线",
        capture ? mm(capture.forward) : "—",
        handoff ? mm(handoff.forward) : "未交权",
        handoff ? signed(Math.round(handoff.heading / DEG)) + "°" : "—"
      ];
    } else {
      const { wheels } = curve;
      const end = displacement(wheels, duration);
      values = [
        wheels.left.toFixed(3) + " / " + wheels.right.toFixed(3) + (wheels.limited ? " · 限幅" : ""),
        Number.isFinite(wheels.radius) ? mm(wheels.radius) : "直线",
        mm(end.forward) + " / " + mm(Math.abs(end.lateral)) + (Math.abs(end.lateral) < 0.0005 ? "" : end.lateral > 0 ? " 左" : " 右"),
        Number.isFinite(wheels.radius) ? mm(forwardAtFifty(curve)) : "—"
      ];
    }
    values.forEach(value => {
      const cell = row.insertCell();
      cell.textContent = value;
    });
    return row;
  });
  el("rows").replaceChildren(...rows);

  const [reference, alternative] = curves;
  if (isRejoin) {
    const seen = [reference, alternative].map(curve => curve.trace.firstSeen);
    const difference = seen.every(Boolean) ? Math.round((seen[1].forward - seen[0].forward) * 1000) : null;
    el("insight").textContent = difference === null
      ? "模型中至少一组没扫到线。可以调整横距和探头前伸，观察接线条件怎么变。"
      : "这组模型里，对照速度首次见线时" + (difference === 0 ? "前进距离约相同。" :
        (difference < 0 ? "少" : "多") + "前进 " + Math.abs(difference) + " mm。") +
        " 交权只看灰度居中，车头仍可能斜着。";
  } else if (mode === "error") {
    el("insight").textContent = "基础速度固定为 " + reference.speed.toFixed(2) + " m/s。误差绝对值越大，差速越大，直到触发限幅。";
  } else if (reference.error === 0) {
    el("insight").textContent = "误差为零时两轮等速，三条轨迹都沿同一条直线前进。";
  } else {
    const difference = Math.round((forwardAtFifty(alternative) - forwardAtFifty(reference)) * 1000);
    const message = difference === 0 ? "前进距离约相同。" :
      (difference < 0 ? "少" : "多") + "前进约 " + Math.abs(difference) + " mm。";
    el("insight").textContent = "同样转过 50°，对照速度比绕行基准" + message +
      (reference.wheels.limited || alternative.wheels.limited ? " 现在有轮速指令触及限幅。" : "");
  }
}

function draw() {
  if (!curves.length) return;
  const width = chart.clientWidth;
  const height = chart.clientHeight;
  if (!width || !height) return;
  const pixelRatio = Math.min(window.devicePixelRatio || 1, 3);
  chart.width = Math.round(width * pixelRatio);
  chart.height = Math.round(height * pixelRatio);
  ctx.setTransform(pixelRatio, 0, 0, pixelRatio, 0, 0);

  const isRejoin = mode === "rejoin";
  const paths = curves.map(curve => isRejoin ? curve.trace.path : Array.from({ length: 97 }, (_, index) =>
    displacement(curve.wheels, duration * index / 96)));
  const guideLength = isRejoin
    ? clamp(Math.max(...curves.map(curve => (curve.trace.handoff || curve.trace.firstSeen || curve.trace.end).forward)) + 0.08, 0.20, 0.65)
    : 0;
  const guide = isRejoin ? Array.from({ length: 65 }, (_, index) => {
    const progress = index / 64;
    const lateralProgress = Math.min(1, progress / 0.80);
    return {
      lateral: lineOffset * lateralProgress ** 2 * (3 - 2 * lateralProgress),
      forward: guideLength * progress
    };
  }) : [];
  const points = [...paths.flat(), ...guide];
  const left = Math.min(-0.045, ...points.map(point => -point.lateral));
  const right = Math.max(0.045, ...points.map(point => -point.lateral));
  const bottom = Math.min(-0.025, ...points.map(point => point.forward));
  const top = Math.max(0.045, ...points.map(point => point.forward));
  const frame = { x: 35, y: 38, width: width - 60, height: height - 65 };
  const scale = Math.min(frame.width / (right - left + 0.035), frame.height / (top - bottom + 0.035));
  const origin = {
    x: frame.x + frame.width / 2 - scale * (left + right) / 2,
    y: frame.y + frame.height / 2 + scale * (top + bottom) / 2
  };
  const plotX = point => origin.x - point.lateral * scale;
  const plotY = point => origin.y - point.forward * scale;
  const gridStep = [0.01, 0.02, 0.05, 0.10, 0.20, 0.50].find(step => step * scale >= 35) || 1;

  ctx.save();
  ctx.beginPath();
  ctx.rect(frame.x, frame.y, frame.width, frame.height);
  ctx.clip();
  ctx.font = "12px ui-monospace, monospace";
  ctx.lineWidth = 1;
  const grid = (low, high, drawLine) => {
    for (let tick = Math.ceil(low / gridStep); tick <= high / gridStep; tick++) {
      ctx.strokeStyle = tick === 0 ? "#5e7385" : "#2d3c49";
      ctx.fillStyle = "#a3b6c5";
      drawLine(tick * gridStep);
    }
  };
  grid((frame.x - origin.x) / scale, (frame.x + frame.width - origin.x) / scale, value => {
    const x = origin.x + scale * value;
    ctx.beginPath(); ctx.moveTo(x, frame.y); ctx.lineTo(x, frame.y + frame.height); ctx.stroke();
    ctx.textAlign = "center";
    if (value) ctx.fillText(Math.round(value * 1000), x, frame.y + frame.height - 5);
  });
  grid((origin.y - frame.y - frame.height) / scale, (origin.y - frame.y) / scale, value => {
    const y = origin.y - scale * value;
    ctx.beginPath(); ctx.moveTo(frame.x, y); ctx.lineTo(frame.x + frame.width, y); ctx.stroke();
    ctx.textAlign = "left";
    if (value) ctx.fillText(Math.round(value * 1000), frame.x + 4, y - 4);
  });

  function traceLine(path) {
    ctx.beginPath();
    path.forEach((point, step) => {
      if (step === 0) ctx.moveTo(plotX(point), plotY(point));
      else ctx.lineTo(plotX(point), plotY(point));
    });
    ctx.stroke();
  }

  if (isRejoin) {
    const lineX = plotX({ lateral: lineOffset });
    ctx.fillStyle = "#7697ac24";
    ctx.fillRect(lineX - 0.010 * scale, frame.y, 0.020 * scale, frame.height);
    ctx.strokeStyle = "#768f9e85";
    ctx.lineWidth = 1;
    ctx.setLineDash([3, 4]);
    ctx.beginPath(); ctx.moveTo(lineX, frame.y); ctx.lineTo(lineX, frame.y + frame.height); ctx.stroke();
    ctx.strokeStyle = "#8397a8";
    ctx.lineWidth = 1.7;
    ctx.setLineDash([2, 4]);
    traceLine(guide);
    ctx.setLineDash([]);
    ctx.fillStyle = "#c6d6e1";
    ctx.textAlign = "center";
    ctx.font = "13px system-ui, sans-serif";
    ctx.fillText("赛道中心", lineX, frame.y + 15);
  }

  paths.forEach((path, index) => {
    const color = curves[index].color;
    ctx.lineWidth = 3;
    ctx.lineCap = "round";
    ctx.setLineDash([[], [7, 5], [2, 5]][index]);
    ctx.strokeStyle = color;
    traceLine(path);
    ctx.setLineDash([]);
    const end = path[path.length - 1];
    const x = plotX(end);
    const y = plotY(end);
    ctx.fillStyle = color;
    ctx.lineWidth = 1.6;
    if (isRejoin) {
      const { firstSeen, capture, handoff } = curves[index].trace;
      if (firstSeen) {
        ctx.beginPath(); ctx.arc(plotX(firstSeen), plotY(firstSeen), 4.5, 0, Math.PI * 2); ctx.stroke();
      }
      if (capture) ctx.strokeRect(plotX(capture) - 3, plotY(capture) - 3, 6, 6);
      if (!handoff) {
        ctx.beginPath();
        ctx.moveTo(x - 4, y - 4); ctx.lineTo(x + 4, y + 4);
        ctx.moveTo(x + 4, y - 4); ctx.lineTo(x - 4, y + 4);
        ctx.stroke();
      }
    }
    if (!isRejoin || curves[index].trace.handoff) {
      ctx.beginPath(); ctx.arc(x, y, 4, 0, Math.PI * 2); ctx.fill();
    }
    ctx.beginPath();
    ctx.moveTo(x, y);
    ctx.lineTo(x - Math.sin(end.heading) * 12, y - Math.cos(end.heading) * 12);
    ctx.stroke();
  });
  ctx.fillStyle = "#eef5fa";
  ctx.beginPath(); ctx.arc(origin.x, origin.y, 3, 0, Math.PI * 2); ctx.fill();
  ctx.restore();

  ctx.font = "13px system-ui, sans-serif";
  ctx.fillStyle = "#acbecb";
  ctx.textAlign = "left";
  ctx.fillText("纵向 mm", 13, 23);
  ctx.textAlign = "right";
  ctx.fillText("横向 mm · 左负右正", width - 13, height - 8);
}

controls.forEach(control => control.addEventListener("input", update));
controls.filter(control => control.type === "number").forEach(control => control.addEventListener("change", () => {
  control.value = readNumber(control.id);
  update();
}));
buttons.forEach(button => button.addEventListener("click", () => {
  mode = button.dataset.mode;
  update();
}));
presets.forEach(button => button.addEventListener("click", () => {
  el("error").value = button.dataset.error;
  update();
}));
new ResizeObserver(draw).observe(chart);
update();

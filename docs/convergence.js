/* Adapted for MoPDF from mofan6.github.io/moect, © MOFAN, GPL-3.0. */
"use strict";

(() => {
  const section = document.querySelector(".closing-section");
  const canvas = section.querySelector(".closing-field");
  const context = canvas.getContext("2d");
  if (!context) return;
  const symbol = section.querySelector(".closing-symbol");
  const download = section.querySelector(".closing-download");
  const reduced = matchMedia("(prefers-reduced-motion: reduce)");
  const finePointer = matchMedia("(pointer: fine)");
  const mask = document.createElement("canvas");
  mask.width = mask.height = 512;
  const ink = mask.getContext("2d", { willReadFrequently: true });

  // The two paper folds use the same outline as the MoPDF desktop icon.
  if (!ink) return;
  ink.scale(8, 8);
  ink.fillStyle = "#e2d4fb";
  ink.fill(new Path2D("M12 47V16H21L32 31L43 16H52V47H43V30L32 45L21 30V47Z"));
  ink.fillStyle = "#af90db";
  ink.fill(new Path2D("M21 30L32 31L43 16L32 45Z"));
  const image = ink.getImageData(0, 0, 512, 512).data;
  const glow = document.createElement("canvas");
  glow.width = glow.height = 32;
  const glowContext = glow.getContext("2d");
  const halo = glowContext.createRadialGradient(16, 16, 0, 16, 16, 16);
  halo.addColorStop(0, "rgba(221, 211, 248, .3)");
  halo.addColorStop(0.2, "rgba(189, 163, 237, .08)");
  halo.addColorStop(1, "rgba(189, 163, 237, 0)");
  glowContext.fillStyle = halo;
  glowContext.fillRect(0, 0, 32, 32);

  let width = 0,
    height = 0,
    centerX = 0,
    centerY = 0,
    copyTop = 0;
  let particles = [],
    gather = 0,
    targetGather = 0,
    elapsed = 0;
  let frame = 0,
    lastTime = 0,
    lastDraw = 0;
  let visible = false,
    entered = false;
  let emphasis = 0,
    targetEmphasis = 0;
  let pointerX = -1000,
    pointerY = -1000,
    seed = 917;
  const clamp = (v) => Math.max(0, Math.min(1, v));
  const smooth = (v) => {
    const t = clamp(v);
    return t * t * (3 - 2 * t);
  };
  function random() {
    seed = (seed * 1664525 + 1013904223) >>> 0;
    return seed / 4294967296;
  }

  function updateGather() {
    const bounds = section.getBoundingClientRect();
    targetGather = clamp(
      (innerHeight - bounds.top - centerY) / (innerHeight * 0.55),
    );
  }
  function resize() {
    width = section.clientWidth;
    height = section.clientHeight;
    centerX = width / 2;
    centerY = symbol.offsetTop + symbol.offsetHeight / 2;
    copyTop = section.querySelector("h2").offsetTop;
    const dpr = Math.min(
      devicePixelRatio || 1,
      1.5,
      Math.sqrt(850000 / (width * height)),
    );
    canvas.width = Math.round(width * dpr);
    canvas.height = Math.round(height * dpr);
    context.setTransform(dpr, 0, 0, dpr, 0, 0);
    const small = width < 600;
    const scale = (small ? 270 : 340) / 512;
    const step = small ? 10 : 8;
    particles = [];
    seed = 917;
    for (let y = 100; y < 420; y += step)
      for (let x = 80; x < 420; x += step) {
        const sampleX = Math.round(x + (random() - 0.5) * step * 0.85);
        const sampleY = Math.round(y + (random() - 0.5) * step * 0.85);
        const index = (sampleY * 512 + sampleX) * 4;
        if (image[index + 3] < 180) continue;
        const angle = random() * Math.PI * 2;
        const vertical = random() * 2 - 1;
        const radial = Math.sqrt(1 - vertical * vertical);
        const radius = 0.45 + random() * 0.55;
        particles.push({
          tx: (sampleX - 256) * scale,
          ty: (sampleY - 252) * scale,
          tz: image[index] < 190 ? -9 : 8,
          sx: Math.cos(angle) * radial * radius * Math.min(width * 0.47, 340),
          sy: vertical * radius * 180,
          sz: Math.sin(angle) * radial * radius * 150,
          phase: random() * Math.PI * 2,
          size: 1 + random() * 0.8,
          opacity: 0.55 + random() * 0.4,
          color: `${image[index]}, ${image[index + 1]}, ${image[index + 2]}`,
          glimmer: random() > 0.96,
        });
      }
    updateGather();
    if (needsStillFrame()) drawStillFrame();
    else render(elapsed, gather);
    section.dataset.particleField = "ready";
  }

  function render(time, amount) {
    context.clearRect(0, 0, width, height);
    const formed = smooth(amount);
    const fade = reduced.matches ? 1 : 1 - Math.exp(-time * 1.7);
    const rotateY = Math.sin(time * 0.16) * 0.09;
    const rotateZ = Math.sin(time * 0.12) * 0.025;
    const cy = Math.cos(rotateY),
      sy = Math.sin(rotateY);
    const cz = Math.cos(rotateZ),
      sz = Math.sin(rotateZ);
    const float = 4 * (1 - formed) + 0.6;
    context.globalCompositeOperation = "lighter";
    particles.forEach((p) => {
      const drift = time * 0.035;
      const sx = p.sx * Math.cos(drift) + p.sz * Math.sin(drift);
      let x =
        sx * (1 - formed) +
        p.tx * formed +
        Math.sin(time * 0.4 + p.phase) * float;
      let y =
        p.sy * (1 - formed) +
        p.ty * formed +
        Math.cos(time * 0.35 + p.phase) * float;
      const z = p.sz * (1 - formed) + p.tz * formed;
      const rotatedX = x * cy + z * sy;
      const rotatedZ = z * cy - x * sy;
      const perspective = 700 / (700 - rotatedZ);
      x = centerX + (rotatedX * cz - y * sz) * perspective;
      y =
        centerY +
        (rotatedX * sz + y * cz) * perspective +
        Math.sin(time * 0.3) * 1.5;
      // Light stays in the symbol's stage, clear of the heading below.
      const clearance = 1 - smooth((y - copyTop + 28) / 30);
      const edge = smooth(Math.min(x, width - x) / 35);
      const shimmer = 0.88 + Math.sin(time * 0.8 + p.phase) * 0.12;
      const alpha =
        p.opacity *
        fade *
        clearance *
        edge *
        shimmer *
        (0.65 + formed * 0.25 + emphasis * 0.08);
      if (alpha < 0.01) return;
      if (finePointer.matches && !reduced.matches) {
        const dx = x - pointerX,
          dy = y - pointerY;
        const distance = Math.hypot(dx, dy);
        if (distance > 0.1 && distance < 65) {
          const push = Math.pow(1 - distance / 65, 2) * 8;
          x += (dx / distance) * push;
          y += (dy / distance) * push;
        }
      }
      const size = p.size * perspective * (0.9 + formed * 0.2);
      context.globalAlpha = alpha;
      context.fillStyle = `rgb(${p.color})`;
      context.beginPath();
      context.arc(x, y, size * 0.56, 0, Math.PI * 2);
      context.fill();
      if (p.glimmer) {
        context.globalAlpha = alpha * 0.42;
        context.drawImage(glow, x - 6, y - 6, 12, 12);
      }
    });
    context.globalAlpha = 1;
    context.globalCompositeOperation = "source-over";
  }
  function canRun() {
    return (
      entered &&
      visible &&
      !document.hidden &&
      !reduced.matches &&
      !document.body.classList.contains("motion-paused")
    );
  }
  function needsStillFrame() {
    return (
      reduced.matches ||
      (elapsed === 0 && document.body.classList.contains("motion-paused"))
    );
  }
  function drawStillFrame() {
    elapsed = Math.max(elapsed, 6);
    gather = 1;
    render(elapsed, gather);
  }
  function animate(timestamp) {
    frame = 0;
    if (!canRun()) return;
    const dt = lastTime ? Math.min((timestamp - lastTime) / 1000, 0.08) : 0;
    lastTime = timestamp;
    elapsed += dt;
    const blend = 1 - Math.exp(-dt * 3);
    gather += (targetGather - gather) * blend;
    emphasis += (targetEmphasis - emphasis) * blend;
    if (timestamp - lastDraw >= 1000 / (width < 600 ? 24 : 30)) {
      render(elapsed, gather);
      lastDraw = timestamp;
    }
    frame = requestAnimationFrame(animate);
  }
  function syncPlayback() {
    cancelAnimationFrame(frame);
    frame = 0;
    lastTime = 0;
    if (needsStillFrame()) drawStillFrame();
    if (canRun()) frame = requestAnimationFrame(animate);
  }
  new ResizeObserver(resize).observe(section);
  new IntersectionObserver(
    ([entry]) => {
      visible = entry.isIntersecting;
      if (entry.intersectionRatio >= 0.28) entered = true;
      updateGather();
      syncPlayback();
    },
    { threshold: [0, 0.28] },
  ).observe(section);
  new MutationObserver(syncPlayback).observe(document.body, {
    attributes: true,
    attributeFilter: ["class"],
  });
  addEventListener("scroll", updateGather, { passive: true });
  reduced.addEventListener("change", syncPlayback);
  document.addEventListener("visibilitychange", syncPlayback);
  section.addEventListener(
    "pointermove",
    (event) => {
      if (!finePointer.matches || reduced.matches) return;
      const bounds = section.getBoundingClientRect();
      pointerX = event.clientX - bounds.left;
      pointerY = event.clientY - bounds.top;
    },
    { passive: true },
  );
  section.addEventListener("pointerleave", () => {
    pointerX = pointerY = -1000;
  });
  download.addEventListener("pointerenter", () => {
    targetEmphasis = 1;
  });
  download.addEventListener("pointerleave", () => {
    targetEmphasis = 0;
  });
  download.addEventListener("focus", () => {
    targetEmphasis = 1;
  });
  download.addEventListener("blur", () => {
    targetEmphasis = 0;
  });
  resize();
})();

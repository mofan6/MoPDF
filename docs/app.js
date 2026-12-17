"use strict";

// Shared navigation and motion behavior adapted from mofan6.github.io/moect.
function readPreference(key) {
  try {
    return localStorage.getItem(key);
  } catch {
    return null;
  }
}

function savePreference(key, value) {
  try {
    localStorage.setItem(key, value);
  } catch {
    /* Preferences are optional. */
  }
}

const $ = (selector) => document.querySelector(selector);
const all = (selector) => [...document.querySelectorAll(selector)];
const state = {
  language: readPreference("mopdf-site-language") === "en" ? "en" : "zh",
  motionPaused: readPreference("mopdf-motion-paused") === "true",
};
const downloadToggle = document.querySelector("#download-toggle");
const downloadMenu = document.querySelector("#download-menu");
const mobileMenuToggle = document.querySelector(".mobile-menu-toggle");
const mobileNav = document.querySelector("#mobile-nav");
const reducedMotion = matchMedia("(prefers-reduced-motion: reduce)");
const narrowScreen = matchMedia("(max-width: 760px)");
let toastTimeout;
const t = (zh, en) => (state.language === "zh" ? zh : en);
const motionEnabled = () => !state.motionPaused && !reducedMotion.matches;

function showToast(message) {
  const toast = document.querySelector("#toast");
  toast.textContent = message;
  toast.classList.add("is-visible");
  clearTimeout(toastTimeout);
  toastTimeout = setTimeout(() => toast.classList.remove("is-visible"), 3500);
}

// The static download cards also work without JavaScript.
const preferred = $(".downloads [data-arch=x64] a");
$(".primary-download").href = preferred.href;
$("#primary-size").textContent = " · " + preferred.querySelector("small").textContent;
for (const card of all(".downloads article")) {
  const group = card.querySelector(".formats").cloneNode(true);
  for (const link of group.querySelectorAll("a")) {
    const arch = document.createElement("b");
    arch.textContent = card.dataset.arch;
    link.prepend(arch);
  }
  downloadMenu.append(group);
}
downloadToggle.hidden = false;
downloadMenu.addEventListener("click", (event) => {
  if (event.target.closest("a")) setDownloadMenu(false);
});

function setDownloadMenu(open, restoreFocus = false) {
  downloadToggle.setAttribute("aria-expanded", String(open));
  downloadMenu.hidden = !open;
  if (restoreFocus) downloadToggle.focus();
}

downloadToggle.addEventListener("click", () =>
  setDownloadMenu(downloadMenu.hidden),
);
downloadToggle.addEventListener("keydown", (event) => {
  if (event.key === "ArrowDown") {
    event.preventDefault();
    setDownloadMenu(true);
    downloadMenu.querySelector("a").focus();
  }
});
downloadMenu.addEventListener("keydown", (event) => {
  const links = [...downloadMenu.querySelectorAll("a")];
  const index = links.indexOf(document.activeElement);
  if (event.key === "ArrowDown" || event.key === "ArrowUp") {
    event.preventDefault();
    const offset = event.key === "ArrowDown" ? 1 : -1;
    links[(index + offset + links.length) % links.length].focus();
  }
});
document.addEventListener("click", (event) => {
  if (!event.target.closest(".download-wrap")) setDownloadMenu(false);
  if (!event.target.closest(".site-header")) closeMobileMenu();
});
document.addEventListener("keydown", (event) => {
  if (event.key === "Escape") {
    if (!downloadMenu.hidden) setDownloadMenu(false, true);
    if (!mobileNav.hidden) {
      closeMobileMenu();
      mobileMenuToggle.focus();
    }
  }
});
$(".download-wrap").addEventListener("focusout", (event) => {
  if (
    event.relatedTarget &&
    !document.querySelector(".download-wrap").contains(event.relatedTarget)
  ) {
    setDownloadMenu(false);
  }
});

function closeMobileMenu() {
  mobileNav.hidden = true;
  mobileMenuToggle.setAttribute("aria-expanded", "false");
}

mobileMenuToggle.addEventListener("click", () => {
  const open = mobileNav.hidden;
  mobileNav.hidden = !open;
  mobileMenuToggle.setAttribute("aria-expanded", String(open));
});
mobileNav.addEventListener("click", (event) => {
  if (event.target.closest("a")) closeMobileMenu();
});
narrowScreen.addEventListener("change", closeMobileMenu);

const translations = all("[data-en]").map((node) => [node, node.textContent]);
const labels = all("[data-label]").map((node) => [node, node.getAttribute("aria-label")]);

// The reader uses the same palette order and colors as app/src/MoScheme.h.
// Name, translation, accent, sky, mist, ridge, sun and panel (dark variant).
const palettes = [
  ["雨过天青", "Celadon",   "#90d9c1", "#173739", "#4c7770", "#082526", "#f8dfa8", "#162828"],
  ["竹影松风", "Bamboo",    "#b5d2a7", "#304033", "#778770", "#21362a", "#f5e6c2", "#252d27"],
  ["远山青黛", "Indigo",    "#9dc9ff", "#15294d", "#526f9c", "#0d1c38", "#f8ebca", "#172539"],
  ["水墨云岚", "Ink wash",  "#c1d6d4", "#283136", "#707b80", "#11191c", "#edd7af", "#1e2427"],
  ["朱砂落照", "Cinnabar",  "#e9ad9e", "#503538", "#a07265", "#422728", "#f9e2bf", "#302726"],
  ["桂子金秋", "Osmanthus", "#e4c894", "#483d2d", "#998461", "#372f20", "#f8e8c4", "#2d2a23"],
  ["海棠春晓", "Begonia",   "#e9b1c7", "#493340", "#936b7d", "#392532", "#f7e4ce", "#30272b"],
  ["紫藤暮雪", "Wisteria",  "#cfb7e6", "#3e3450", "#887597", "#30263f", "#f0e4d6", "#2b2732"],
];
// Light variants in the same order, including their pale panel backgrounds.
const lightPalettes = [
  ["#196962", "#bedbd0", "#f7f1dc", "#236a62", "#e58253", "#f0f6f3"],
  ["#4d6945", "#d8e2c5", "#faf6e8", "#647e57", "#c39b62", "#f4f6f0"],
  ["#305e90", "#b0cce7", "#f6f1e4", "#264d78", "#e18d66", "#f0f5fa"],
  ["#394e54", "#c7d1d0", "#f6f3ea", "#354549", "#bb5b43", "#f3f4f1"],
  ["#925044", "#f1cfbf", "#fcf2e3", "#a35d50", "#cd7258", "#f9f5f2"],
  ["#845c33", "#ecd7ad", "#fbf3e1", "#947044", "#c18a4d", "#f9f7ef"],
  ["#904e63", "#ecd0d8", "#fbf1e8", "#9a5b70", "#cc827e", "#faf5f6"],
  ["#735885", "#ddd2e9", "#f9f1ec", "#7d638e", "#bf837c", "#f8f6fa"],
];
let activePalette = palettes.length - 1;
let previewLight = false;
$("#preview-mode").addEventListener("click", () => {
  previewLight = !previewLight;
  selectPalette(activePalette, true);
});
const swatches = palettes.map((palette, index) => {
  const button = document.createElement("button");
  button.type = "button";
  button.style.setProperty("--swatch", palette[2]);
  button.addEventListener("click", () => selectPalette(index));
  $(".accent-picker").append(button);
  return button;
});
function selectPalette(index, modeChanged = false) {
  const preview = $("#appearance-preview");
  const changed = modeChanged || activePalette !== index;
  activePalette = index;
  preview.classList.toggle("light", previewLight);
  $("#preview-mode").setAttribute("aria-pressed", String(previewLight));
  $("#preview-mode").title = previewLight ? t("切换深色", "Dark mode") : t("切换浅色", "Light mode");
  $("#preview-mode use").setAttribute("href", previewLight ? "#i-moon" : "#i-sun");
  swatches.forEach((button, i) => {
    button.title = t(palettes[i][0], palettes[i][1]);
    button.setAttribute("aria-label", button.title);
    button.setAttribute("aria-pressed", String(index === i));
  });
  $("#accent-label").textContent = swatches[index].title;
  const colors = previewLight ? lightPalettes[index] : palettes[index].slice(2);
  ["accent", "sky", "mist", "ridge", "sun", "panel"].forEach((name, i) => {
    preview.style.setProperty("--" + name, colors[i]);
  });
  if (changed && motionEnabled() && !preview.closest(".demo-paused")) {
    preview.animate([{ opacity: .7, scale: .985 }, { opacity: 1, scale: 1 }], { duration: 200 });
  }
}

function updateMotion() {
  document.body.classList.toggle(
    "motion-paused",
    state.motionPaused || reducedMotion.matches,
  );
  const button = document.querySelector("#motion-toggle");
  button.setAttribute("aria-pressed", String(state.motionPaused));
  button.querySelector("span").textContent = state.motionPaused
    ? t("继续播放动画", "Resume animations")
    : t("暂停页面动画", "Pause animations");
  button
    .querySelector("use")
    .setAttribute("href", state.motionPaused ? "#i-play" : "#i-pause");
  button.hidden = reducedMotion.matches;
}
document.querySelector("#motion-toggle").addEventListener("click", () => {
  state.motionPaused = !state.motionPaused;
  savePreference("mopdf-motion-paused", String(state.motionPaused));
  updateMotion();
});
reducedMotion.addEventListener("change", updateMotion);

const gallery = $("#gallery-dialog");
function setScreenshot(button) {
  all("[data-gallery]").forEach((item) => item.setAttribute("aria-pressed", String(button === item)));
  const path = "images/" + button.dataset.gallery + ".png";
  $("#gallery-image").alt = "MoPDF · " + button.textContent;
  $("#gallery-image").src = path;
  $("#gallery-full").href = path;
}
$("#show-screenshots").addEventListener("click", (event) => {
  if (!gallery.showModal || event.ctrlKey || event.metaKey || event.shiftKey || event.altKey) return;
  event.preventDefault();
  setScreenshot($("[data-gallery]"));
  gallery.showModal();
});
all("[data-gallery]").forEach((button) =>
  button.addEventListener("click", () => setScreenshot(button)));
$(".dialog-close").addEventListener("click", () => gallery.close());
gallery.addEventListener("click", (event) => {
  if (event.target !== gallery) return;
  const rect = gallery.getBoundingClientRect();
  if (event.clientX < rect.left || event.clientX > rect.right ||
      event.clientY < rect.top || event.clientY > rect.bottom) gallery.close();
});

$("[data-copy]").addEventListener("click", async () => {
  const code = $(".code-copy code");
  try {
    await navigator.clipboard.writeText(code.textContent);
    showToast(t("已复制克隆命令", "Clone command copied"));
  } catch {
    const range = document.createRange();
    range.selectNodeContents(code);
    const selection = getSelection();
    selection.removeAllRanges();
    selection.addRange(range);
    showToast(t("已选中命令，请手动复制", "Command selected. Copy it manually."));
  }
});

function setLanguage(language) {
  state.language = language;
  document.documentElement.lang = t("zh-CN", "en");
  document.title = t("MoPDF · 轻快的 Windows PDF 阅读器", "MoPDF · Lightweight PDF reader for Windows");
  for (const [node, zh] of translations) node.textContent = t(zh, node.dataset.en);
  for (const [node, zh] of labels) {
    const label = t(zh, node.dataset.label);
    node.setAttribute("aria-label", label);
    if (node.matches("button")) node.title = label;
  }
  for (const button of all("[data-language]")) {
    button.setAttribute("aria-pressed", String(button.dataset.language === language));
  }
  $(".preview-surface").alt = t(
    "MoPDF 紫藤暮雪深色主题下的阅读窗口，左侧展开文档目录",
    "MoPDF in the dark Wisteria theme with the document outline open",
  );
  selectPalette(activePalette);
  updateMotion();
}
all("[data-language]").forEach((button) => button.addEventListener("click", () => {
  setLanguage(button.dataset.language);
  savePreference("mopdf-site-language", state.language);
}));
setLanguage(state.language);
document.documentElement.classList.add("enhanced");

if ("IntersectionObserver" in window && !reducedMotion.matches) {
  document.documentElement.classList.add("js-motion");
  const observer = new IntersectionObserver(
    (entries) => {
      entries.forEach((entry) => {
        if (entry.isIntersecting) {
          entry.target.classList.add("is-visible");
          observer.unobserve(entry.target);
        }
      });
    },
    { threshold: 0.08 },
  );
  document
    .querySelectorAll(".reveal")
    .forEach((element) => observer.observe(element));
}

"use strict";

// Shared navigation, motion and reveal behavior adapted from mofan6.github.io/moect.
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
  demoTheme: readPreference("mopdf-demo-theme") === "light" ? "light" : "dark",
  motionPaused: readPreference("mopdf-motion-paused") === "true",
};
const appWindow = document.querySelector(".app-window");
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

// Pages share line numbers across languages so highlights survive a language change.
const pages = [
  {
    zh: ["湖上初晴", "晨雾散开，湖面只剩一条细细的船影。", "水鸟贴着芦苇飞过去，翅尖掠过水时，远处的山也跟着晃了一下。", "渡口的木椅还湿着。我把背包放在石头上，等第一班船靠岸。"],
    en: ["After the rain", "As the mist lifted, the lake came into view.", "A bird flew low over the reeds. Its wingtips touched the water and the mountains trembled.", "The bench was still wet. I set my bag on a stone and waited for the first ferry."],
  },
  {
    zh: ["松间石阶", "雾散以后，沿着石阶上山。", "松针上还挂着雨珠。风一吹，树下又下起一阵小雨。", "从石阶回望，湖面像一块青玉。我认出了早上坐过的那条船，正停在对岸。"],
    en: ["The pine trail", "Once the mist lifts, follow the steps.", "Drops of water clung to the pine needles. Each gust of wind brought a little more rain.", "From the trail, the lake looked like jade. I spotted my morning ferry on the far shore."],
  },
  {
    zh: ["暮色归舟", "归舟划过湖面，漾起晚霞。", "船夫把桨收进舱里，任小船慢慢向岸边漂去。", "山里的灯一盏接一盏地亮了。我合上手记，夹进一枚路上捡来的松针。"],
    en: ["The last ferry", "A boat crossed the lake at dusk.", "The ferryman pulled in the oars and let the current carry us toward the shore.", "One by one, lights appeared on the hillside. I slipped a pine needle between the pages of my journal."],
  },
];
const stage = $(".paper-stage");
const search = $("#search-input");
const historyStack = [];
const highlights = new Set(["0-1"]);
let page = 0;
let tool = "marker";
let zoom = 100;
let matches = [];
let matchIndex = -1;

function hint() {
  $("#demo-hint").textContent = tool === "marker"
    ? t("点击句子加高亮，或搜索「湖面」试试", "Click a sentence to highlight it, or search for “lake”")
    : t("点击高亮的句子擦除标注", "Click a highlighted sentence to erase it");
}

function setOutline(open) {
  $("#toc-toggle").setAttribute("aria-expanded", String(open));
  $("#outline").hidden = !open;
}
$("#toc-toggle").addEventListener("click", () => setOutline($("#outline").hidden));
narrowScreen.addEventListener("change", () => setOutline(!narrowScreen.matches));
setOutline(!narrowScreen.matches);

function makeChapters() {
  $("#chapters").replaceChildren(...pages.map((entry, index) => {
    const button = document.createElement("button");
    button.type = "button";
    button.textContent = entry[state.language][0];
    button.dataset.number = String(index + 1).padStart(2, "0");
    button.addEventListener("click", () => {
      navigate(index);
      if (narrowScreen.matches) {
        setOutline(false);
        stage.focus({ preventScroll: true });
      }
    });
    return button;
  }));
}

function annotate(button, id) {
  const add = tool === "marker";
  if (add === highlights.has(id)) return;
  historyStack.push({ page, id, add });
  if (add) highlights.add(id);
  else highlights.delete(id);
  button.classList.toggle("highlighted", add);
  button.setAttribute("aria-pressed", String(add));
  $("#undo").disabled = false;
}

function renderPage() {
  $("#prev").disabled = page === 0;
  $("#next").disabled = page === pages.length - 1;
  $("#page-no").textContent = (page + 1) + " / " + pages.length;
  $("#folio").textContent = t("山行手记", "FIELD NOTES") + "   /   0" + (page + 1);
  $(".paper").dataset.page = page;
  all("#chapters button").forEach((button, i) =>
    button.setAttribute("aria-current", i === page ? "page" : "false"));
  $("#chapters").style.setProperty("--index", page);
  $("#prose").replaceChildren();
  pages[page][state.language].forEach((text, line) => {
    const node = line ? document.createElement("button") : $("#article-title");
    node.replaceChildren();
    let cursor = 0;
    matches.forEach((match, i) => {
      if (match.page !== page || match.line !== line) return;
      const mark = document.createElement("mark");
      mark.textContent = text.slice(match.start, match.end);
      mark.classList.toggle("current", i === matchIndex);
      node.append(text.slice(cursor, match.start), mark);
      cursor = match.end;
    });
    node.append(text.slice(cursor));
    if (!line) return;
    const id = page + "-" + line;
    node.type = "button";
    node.classList.toggle("highlighted", highlights.has(id));
    node.setAttribute("aria-pressed", String(highlights.has(id)));
    node.addEventListener("click", () => annotate(node, id));
    $("#prose").append(node);
  });
  $("#search-count").textContent = !search.value.trim() ? "" :
    (matchIndex === -1 ? "–" : matchIndex + 1) + "/" + matches.length;
  $(".reader-search [type=submit]").disabled = matches.length === 0;
}

function navigate(index, result) {
  if (index < 0 || index >= pages.length) return;
  const direction = Math.sign(index - page);
  $("#chapters").classList.toggle("upward", direction < 0);
  page = index;
  matchIndex = result ?? matches.findIndex((match) => match.page === page);
  renderPage();
  stage.scrollTop = 0;
  const hit = stage.querySelector(".current");
  if (hit) {
    const delta = hit.getBoundingClientRect().bottom - stage.getBoundingClientRect().bottom;
    if (delta > 0) stage.scrollTop += delta + 32;
  }
  if (direction && motionEnabled()) {
    $(".paper").animate([
      { opacity: 0.6, transform: "translateX(" + direction * 14 + "px)" },
      { opacity: 1, transform: "none" },
    ], { duration: 245, easing: "cubic-bezier(.2,.7,.3,1)" });
  }
}

$("#prev").addEventListener("click", () => navigate(page - 1));
$("#next").addEventListener("click", () => navigate(page + 1));
stage.addEventListener("keydown", (event) => {
  if (event.key === "ArrowRight" || event.key === "ArrowLeft") {
    event.preventDefault();
    navigate(page + (event.key === "ArrowRight" ? 1 : -1));
  }
});
all("[data-tool]").forEach((button) => button.addEventListener("click", () => {
  tool = button.dataset.tool;
  all("[data-tool]").forEach((item) => item.setAttribute("aria-pressed", String(item === button)));
  appWindow.dataset.tool = tool;
  hint();
}));
function undoAnnotation() {
  const last = historyStack.pop();
  if (!last) return;
  if (last.add) highlights.delete(last.id);
  else highlights.add(last.id);
  if (last.page !== page) navigate(last.page);
  else renderPage();
  $("#undo").disabled = !historyStack.length;
}
$("#undo").addEventListener("click", undoAnnotation);

function setZoom(value) {
  zoom = value;
  $("#zoom-reset").textContent = zoom + "%";
  $("#larger").disabled = zoom >= 160;
  $("#smaller").disabled = zoom <= 70;
  stage.style.setProperty("--zoom", zoom / 100);
}
$("#smaller").addEventListener("click", () => setZoom(zoom - 10));
$("#larger").addEventListener("click", () => setZoom(zoom + 10));
$("#zoom-reset").addEventListener("click", () => setZoom(100));

function findMatches() {
  const term = search.value.trim().toLowerCase();
  matches = [];
  if (term) {
    pages.forEach((entry, page) => {
      entry[state.language].forEach((text, line) => {
        const source = text.toLowerCase();
        for (let at = source.indexOf(term); at !== -1; at = source.indexOf(term, at + term.length)) {
          matches.push({ page, line, start: at, end: at + term.length });
        }
      });
    });
  }
  if (matches.length) navigate(matches[0].page, 0);
  else {
    matchIndex = -1;
    renderPage();
  }
}
search.addEventListener("input", findMatches);
$(".reader-search form").addEventListener("submit", (event) => {
  event.preventDefault();
  if (!matches.length) return;
  const next = (matchIndex + 1) % matches.length;
  navigate(matches[next].page, next);
});

function setSearchOpen(open) {
  if (!narrowScreen.matches) {
    if (open) search.focus();
    return;
  }
  $("#search-toggle").setAttribute("aria-expanded", String(open));
  $("#search-toggle use").setAttribute("href", open ? "#i-close" : "#i-search");
  const label = open ? t("收起搜索", "Close search") : t("搜索文档", "Search document");
  $("#search-toggle").setAttribute("aria-label", label);
  $("#search-toggle").title = label;
  $(".reader-tools").classList.toggle("search-open", open);
  if (open) {
    setOutline(false);
    search.focus();
  }
}
narrowScreen.addEventListener("change", () => {
  $(".reader-tools").classList.remove("search-open");
  setSearchOpen(false);
});
$("#search-toggle").addEventListener("click", () => {
  setSearchOpen(!$(".reader-tools").classList.contains("search-open"));
});
document.addEventListener("click", (event) => {
  if (!narrowScreen.matches) return;
  if ($(".search-open") && !event.target.closest(".reader-search")) setSearchOpen(false);
  if (!$("#outline").hidden && !event.target.closest("#outline, #toc-toggle")) setOutline(false);
});
appWindow.addEventListener("keydown", (event) => {
  if (event.isComposing) return;
  if (event.ctrlKey && event.key.toLowerCase() === "z" && event.target !== search) {
    event.preventDefault();
    undoAnnotation();
    return;
  }
  if ((event.ctrlKey || event.metaKey) && event.key.toLowerCase() === "f") {
    event.preventDefault();
    setSearchOpen(true);
    search.select();
    return;
  }
  if (event.key !== "Escape") return;
  event.preventDefault();
  if (search.value) {
    search.value = "";
    findMatches();
  }
  if (narrowScreen.matches) {
    if ($(".search-open")) $("#search-toggle").focus();
    if (!$("#outline").hidden) $("#toc-toggle").focus();
    setSearchOpen(false);
    setOutline(false);
  }
});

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

function setDemoTheme(theme) {
  state.demoTheme = theme;
  appWindow.dataset.demoTheme = theme;
  const toggle = $("#demo-theme-toggle");
  toggle.title = theme === "dark" ? t("切换浅色", "Light mode") : t("切换深色", "Dark mode");
  toggle.setAttribute("aria-label", toggle.title);
  toggle.querySelector("use").setAttribute("href", theme === "dark" ? "#i-sun" : "#i-moon");
  savePreference("mopdf-demo-theme", theme);
}
let themeTransitionRunning = false;
document
  .querySelector("#demo-theme-toggle")
  .addEventListener("click", (event) => {
    if (themeTransitionRunning) return;
    const theme = state.demoTheme === "dark" ? "light" : "dark";
    if (
      !document.startViewTransition ||
      reducedMotion.matches ||
      state.motionPaused
    ) {
      setDemoTheme(theme);
      return;
    }
    themeTransitionRunning = true;
    appWindow.classList.add("theme-revealing");
    const bounds = appWindow.getBoundingClientRect();
    const button = event.currentTarget.getBoundingClientRect();
    const x = button.left + button.width / 2 - bounds.left;
    const y = button.top + button.height / 2 - bounds.top;
    const radius = Math.hypot(
      Math.max(x, bounds.width - x),
      Math.max(y, bounds.height - y),
    );
    const transition = document.startViewTransition(() => setDemoTheme(theme));
    transition.ready
      .then(() => {
        document.documentElement.animate(
          {
            clipPath: [
              `circle(0px at ${x}px ${y}px)`,
              `circle(${radius}px at ${x}px ${y}px)`,
            ],
          },
          {
            duration: 735,
            easing: "cubic-bezier(.25,.06,.2,1)",
            pseudoElement: "::view-transition-new(mopdf-app)",
            fill: "both",
          },
        );
      })
      .catch(() => setDemoTheme(theme));
    transition.finished
      .catch(() => {})
      .finally(() => {
        themeTransitionRunning = false;
        appWindow.classList.remove("theme-revealing");
      });
  });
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
$("#show-screenshots").addEventListener("click", () => {
  setScreenshot($('[data-gallery][aria-pressed="true"]'));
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
  search.placeholder = t("搜索文档", "Find in document");
  search.value = "";
  makeChapters();
  findMatches();
  hint();
  selectPalette(activePalette);
  setDemoTheme(state.demoTheme);
  updateMotion();
}
all("[data-language]").forEach((button) => button.addEventListener("click", () => {
  setLanguage(button.dataset.language);
  savePreference("mopdf-site-language", state.language);
}));
setLanguage(state.language);
appWindow.hidden = false;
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

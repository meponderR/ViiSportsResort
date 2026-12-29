import { $, ask, el, guarded, icon, invoke, listen, onClick, pickFiles, segmented, toast } from "./common.js";

const MAX_LOG = 400_000;
let info = null;
let disc = "";
let usDisc = "";
let quest = false;
let running = null; // { started, steps, current } while a build runs
let clock = null;

export function begin(start) {
  info = start;
  disc = start.defaultDisc;
  usDisc = start.defaultUsDisc;
  $("jobs").value = start.defaultJobs;
  $("targets").hidden = !start.questAvailable;
  if (start.os === "macos") $("build-intro").textContent = "From your own disc. This makes the Windows game, which runs here with Wine.";
  if (!start.canStartGames) {
    $("smoke").checked = false;
    $("smoke-row").hidden = true;
  }
}

export const enter = () => (running ? undefined : refresh());

const options = () => ({
  quest,
  disc,
  usDisc,
  smokeTest: $("smoke").checked,
  jobs: Number($("jobs").value) || info.defaultJobs,
  install: $("install").checked,
  pushData: $("push").checked,
  launch: $("launch").checked,
});

async function refresh() {
  const plan = await invoke("build_plan", { options: options() });
  $("smoke-row").hidden = quest || !info.canStartGames;
  $("quest-options").hidden = !quest;
  $("requirements").replaceChildren(...plan.requirements.map(requirement));
  $("steps").replaceChildren(...plan.steps.map(step));
  if (quest && ["install", "push", "launch"].some((id) => $(id).checked)) headset();
  $("rebuild-note").hidden = plan.otherVersion === null;
  if (plan.otherVersion !== null) {
    const what = quest ? "Quest app" : "game";
    $("rebuild-note").textContent = `Your ${what} is still from ${plan.otherVersion ? `version ${plan.otherVersion}` : "an older version"}. ` +
      `Press Build to update it to ${plan.version}. Only the ticked steps are needed.`;
  }
  const missing = plan.requirements.filter((r) => !r.ok && !r.optional);
  if (running) return;
  $("build-start").disabled = missing.length > 0;
  $("build-detail").textContent = missing.length ? `Still needed: ${missing.map((r) => r.name).join(", ")}`
    : plan.steps.some((s) => s.done) ? "Only the ticked steps run." : "The first build takes a while and downloads the compiler. You can keep using the computer.";
}

function requirement(r) {
  const mark = r.ok ? icon("check", "mark good") : r.optional ? icon("dot", "mark") : icon("cross", "mark bad");
  const item = el("li", {}, mark, el("span", {}, el("strong", { textContent: r.name }), el("small",
    ["disc", "us-disc"].includes(r.id) && r.ok ? { textContent: r.detail.split(/[\\/]/).pop(), title: r.detail } : { textContent: r.detail })));
  const action = { disc: () => chooseDisc(false), "us-disc": () => chooseDisc(true), fonts: addFonts }[r.id];
  if (action) {
    const button = el("button", { textContent: r.ok ? "Change" : r.id === "fonts" ? "Add" : "Choose", disabled: running !== null });
    button.addEventListener("click", () => guarded(action));
    item.append(button);
  }
  return item;
}

/** Only a hint: the headset is not needed before the last steps, so this never holds up the page or the build. */
async function headset() {
  const line = (r) => requirement({ id: "headset", name: "Your headset", optional: true, ...r });
  let item = line({ ok: false, detail: "Looking for it…" });
  $("requirements").append(item);
  const found = await invoke("headset").then((name) => ({ ok: true, detail: `${name}, connected` }), (error) => ({ ok: false, detail: String(error) }));
  item.replaceWith(line(found));
}

function finished(steps) {
  if (!quest) return "Your game is ready on the Play page.";
  if (steps.includes("launch")) return "ViiSports is starting on the headset.";
  if (steps.includes("install") || steps.includes("push")) return "Start ViiSports in the headset: it is in the library under Unknown sources.";
  return "The Quest app is ready. It contains the game, so do not share it.";
}

function step(s) {
  const box = el("input", { type: "checkbox", checked: !s.done, disabled: running !== null });
  const item = el("li", { className: s.done ? "done" : "" }, el("label", {}, box, s.title, el("small", { textContent: s.done ? "Done" : "" })));
  item.dataset.id = s.id;
  return item;
}

async function chooseDisc(american) {
  const title = american ? "Your American Wii Sports Resort disc image" : "Your Wii Sports Resort disc image";
  const file = await pickFiles({ title, filters: [{ name: "Disc images", extensions: ["rvz", "iso", "wbfs"] }, { name: "All files", extensions: ["*"] }] });
  if (!file) return;
  if (american) usDisc = file;
  else disc = file;
  await refresh();
}

async function addFonts() {
  const files = await pickFiles({ title: "Choose font_western.bin and font_japanese.bin", multiple: true, filters: [{ name: "Wii system fonts", extensions: ["bin"] }] });
  if (!files?.length) return;
  await invoke("add_fonts", { files });
  await refresh();
}

// ---- running ---------------------------------------------------------------

function setRunning(value) {
  running = value;
  document.body.classList.toggle("busy", !!value);
  $("nav-building").hidden = !value;
  $("build-start").hidden = !!value;
  $("build-cancel").hidden = !value;
  $("build-cancel").disabled = false;
  $("build-progress").hidden = !value;
  document.querySelectorAll("#page-build input, #targets button, #requirements button").forEach((i) => (i.disabled = !!value));
  clearInterval(clock);
  if (value) clock = setInterval(tick, 1000);
}

function tick() {
  const seconds = Math.floor((Date.now() - running.started) / 1000);
  const time = `${Math.floor(seconds / 60)}:${String(seconds % 60).padStart(2, "0")}`;
  const at = running.steps.indexOf(running.current) + 1;
  $("build-detail").textContent = `Step ${Math.max(at, 1)} of ${running.steps.length}, ${time} so far`;
}

function mark(id, className, text) {
  const item = document.querySelector(`#steps [data-id="${id}"]`);
  if (!item) return;
  item.className = className;
  item.querySelector("small").textContent = text;
  if (className === "done") item.querySelector("input").checked = false;
}

const progress = (value) => (value === null ? $("build-progress").removeAttribute("value") : ($("build-progress").value = value));

onClick("build-start", async () => {
  const steps = [...document.querySelectorAll("#steps li")].filter((l) => l.querySelector("input").checked).map((l) => l.dataset.id);
  if (!steps.length) return toast("Every step is done. Tick one to run it again.");
  if (!quest && steps.includes("build") && (await invoke("play_status")).running &&
      !(await ask("Close ViiSports?", "Building replaces the game's files, so it closes the running game.", "Close and build"))) return;
  $("log").textContent = "";
  setRunning({ started: Date.now(), steps, current: null });
  progress(null);
  tick();
  try {
    await invoke("build_start", { options: options(), steps });
  } catch (error) {
    setRunning(null);
    throw error;
  }
});

onClick("build-cancel", async () => {
  $("build-cancel").disabled = true;
  $("build-status").textContent = "Stopping…";
  await invoke("job_cancel");
});
onClick("open-build-log", () => invoke("open", { what: "build-log" }));

function append(lines) {
  const log = $("log");
  const follow = log.scrollHeight - log.scrollTop - log.clientHeight < 40;
  log.append(lines.join("\n") + "\n");
  // The full log is in the file; the page keeps the recent part so it stays responsive.
  if (log.textContent.length > MAX_LOG) log.textContent = log.textContent.slice(-MAX_LOG / 2);
  if (follow) log.scrollTop = log.scrollHeight;
  // Ninja counts "[12/345]" and downloads "  30%".
  for (const line of lines.toReversed()) {
    const ninja = /^\[(\d+)\/(\d+)\]/.exec(line);
    const percent = /^ {2}(\d+)%$/.exec(line);
    if (ninja) return progress((100 * ninja[1]) / ninja[2]);
    if (percent) return progress(Number(percent[1]));
  }
}

listen("build", async (e) => {
  if (!running) setRunning({ started: Date.now(), steps: [], current: null }); // the page was reloaded during a build
  if (e.type === "log") return append(e.lines);
  if (e.type === "step") {
    if (running.current) mark(running.current, "done", "Done");
    running.current = e.id;
    if (!running.steps.includes(e.id)) running.steps.push(e.id);
    mark(e.id, "running", "Running");
    $("build-status").textContent = document.querySelector(`#steps [data-id="${e.id}"] label`).childNodes[1].textContent;
    progress(null);
    return tick();
  }
  const failed = running.current;
  const where = $("build-status").textContent;
  const steps = running.steps;
  setRunning(null);
  await guarded(refresh);
  if (e.cancelled) $("build-status").textContent = "Stopped";
  else if (e.error) {
    $("build-status").textContent = "This step failed";
    $("build-detail").textContent = `${where}: ${e.error}`;
    mark(failed, "failed", "Failed");
  } else {
    $("build-status").textContent = "Finished";
    $("build-detail").textContent = finished(steps);
    toast(quest ? "The Quest build is done." : "Your game is ready.");
  }
});

segmented("targets", (value) => {
  quest = value;
  // What to do with the headset is worth seeing.
  $("build-options").open = quest;
  return refresh();
});
for (const id of ["install", "push", "launch"]) $(id).addEventListener("change", () => guarded(refresh));

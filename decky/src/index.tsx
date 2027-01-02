// vkPost's Decky plugin: the effects of the games that run with vkPost (vkpost %command% or ENABLE_VKPOST=1), from the
// Quick Access menu: on and off, sharpness, the frame rate limit, upscaling and the performance mode, adding and removing
// effects, presets, the before/after view, GPU times, screenshots, reloading the config, and all settings of the effects in
// use, changed with sliders while the game runs and saved into the config.
import {
  ButtonItem,
  DropdownItem,
  Field,
  PanelSection,
  PanelSectionRow,
  SliderField,
  ToggleField,
  staticClasses,
} from "@decky/ui";
import { callable, definePlugin } from "@decky/api";
import { ReactElement, useCallback, useEffect, useRef, useState } from "react";

// vkPost's colors, those of the logo in the README: its red, outlined in white, and a lighter red for text
const VKPOST_RED = "rgb(164, 30, 34)";
const VKPOST_LIGHT_RED = "rgb(232, 92, 94)";

// the arrow of the README's headings (misc/vkPostRightArrow.svg)
function VkPostArrow() {
  return (
    <svg viewBox="4.5 3.5 15 17" width="1em" height="1em" aria-hidden="true">
      <path
        fill={VKPOST_RED}
        stroke="white"
        strokeWidth="0.9"
        d="M 6 11.9999 L 6 9.32992 C 6 6.01992 8.35 4.65992 11.22 6.31992 L 13.53 7.65992 L 15.84 8.99992 C 18.71 10.6599 18.71 13.3699 15.84 15.0299 L 13.53 16.3699 L 11.22 17.7099 C 8.35 19.3399 6 17.9899 6 14.6699 L 6 11.9999 Z"
      />
    </svg>
  );
}

interface Game {
  id: string;
  app: string;
  api: string;
  effects: boolean;
  preset: string;
  presets: string[];
  chain: string[];
  listed: string[] | null; // the effects as the config lists them; null from a vkPost that can't add and remove them
  paused: string[]; // left out by the performance mode now
  split: boolean;
  timings: boolean;
  version: string;
  changed: string[];
  settings: Setting[];
}

// a setting of an effect in use, from the game's settings file (see RuntimeControl in vkPost)
interface Setting {
  effect: string;
  key: string;
  type: "float" | "int" | "bool" | "choice";
  components: number;
  value: string;
  values: number[];
  min: number;
  max: number;
  step: number;
  label: string;
  choices: string[];
  changed: boolean;
}

const status = callable<[], Game[]>("status");
const send = callable<[gameId: string, command: string], boolean>("send");

function apiName(api: string): string {
  return api === "vulkan" ? "Vulkan" : api === "opengl" ? "OpenGL" : api;
}

// a number for the config: without the float noise of the slider (0.30000000000000004)
function configNumber(value: number): string {
  return String(Number(value.toFixed(6)));
}

// how a slider shows a setting: other names and ranges than the config's
interface SliderLook {
  label: string;
  max?: number;
  step?: number;
  off?: string; // what 0 is called
  unit?: string;
  percent?: boolean;
  description?: string;
}

// one or more sliders (a vector has one per component); what was moved last is kept for a moment, so that the status
// read every second doesn't move the slider back before the game took the value
function SettingSliders({
  setting,
  onSet,
  look,
}: {
  setting: Setting;
  onSet: (key: string, value: string) => void;
  look?: SliderLook;
}) {
  const scale = look?.percent ? 100 : 1;
  const max = Math.max(setting.min, Math.min(setting.max, look?.max ?? setting.max)) * scale;
  const [values, setValues] = useState<number[]>(setting.values);
  const lastChange = useRef(0);
  const timer = useRef<number | undefined>(undefined);
  useEffect(() => {
    if (Date.now() - lastChange.current > 2000) setValues(setting.values);
  }, [setting.value]);
  useEffect(() => () => window.clearTimeout(timer.current), []);
  const change = (component: number, value: number) => {
    const next = [...values];
    next[component] = value;
    setValues(next);
    lastChange.current = Date.now();
    // a command per slider stop, not per pixel of the move
    window.clearTimeout(timer.current);
    timer.current = window.setTimeout(() => onSet(setting.key, next.map(configNumber).join(",")), 150);
  };
  return (
    <>
      {values.map((value, component) => (
        <PanelSectionRow key={component}>
          <SliderField
            label={
              (look?.label ?? setting.label) + (setting.components > 1 ? " " + "xyzw"[component] : "") + (setting.changed ? " *" : "")
            }
            description={look?.off !== undefined && value === 0 ? look.off : look?.description}
            value={Math.min(Number((value * scale).toFixed(4)), max)}
            min={setting.min * scale}
            max={max}
            step={look?.step ?? (setting.step > 0 ? setting.step * scale : 0.01)}
            showValue
            valueSuffix={look?.percent ? "%" : look?.unit}
            editableValue
            onChange={(v: number) => change(component, v / scale)}
          />
        </PanelSectionRow>
      ))}
    </>
  );
}

function SettingRow({
  setting,
  onSet,
  name,
  choiceNames,
}: {
  setting: Setting;
  onSet: (key: string, value: string) => void;
  name?: string;
  choiceNames?: Record<string, string>;
}) {
  const label = (name ?? setting.label) + (setting.changed ? " *" : "");
  if (setting.type === "bool") {
    return (
      <PanelSectionRow>
        <ToggleField label={label} checked={setting.value === "on"} onChange={(on: boolean) => onSet(setting.key, on ? "on" : "off")} />
      </PanelSectionRow>
    );
  }
  if (setting.type === "choice") {
    // the built-in effects' options are names, a ReShade shader's combo is the index of its item
    const byIndex = /^[0-9]+$/.test(setting.value);
    const selected = byIndex ? setting.choices[Number(setting.value)] : setting.value;
    return (
      <PanelSectionRow>
        <DropdownItem
          label={label}
          rgOptions={setting.choices.map((choice) => ({ data: choice, label: choiceNames?.[choice] ?? choice }))}
          selectedOption={selected}
          onChange={(option) => onSet(setting.key, byIndex ? String(setting.choices.indexOf(option.data)) : option.data)}
        />
      </PanelSectionRow>
    );
  }
  return <SettingSliders setting={setting} onSet={onSet} />;
}

// the sharpening effects, and the setting that says how much
const SHARPENING: Record<string, string> = {
  cas: "casSharpness",
  rcas: "rcasSharpness",
  dls: "dlsSharpness",
  nis: "nisSharpness",
};

const UPSCALING_NAMES: Record<string, string> = {
  off: "Off",
  fsr: "FSR 1",
  nis: "NVIDIA Image Scaling",
  temporal: "Temporal",
  sharp: "Sharp bilinear (pixel art)",
  integer: "Whole factors",
  bilinear: "Bilinear",
};

// what can be added from the panel: the built-in effects, by what they do (shaders come from the game's menu or the config)
const EFFECT_NAMES: Record<string, string> = {
  cas: "Sharpening (cas)",
  rcas: "FSR sharpening (rcas)",
  nis: "NVIDIA sharpening (nis)",
  dls: "Denoised sharpening (dls)",
  cmaa2: "Anti-aliasing (cmaa2)",
  smaa: "Anti-aliasing (smaa)",
  fxaa: "Fast anti-aliasing (fxaa)",
  taa: "Against shimmering (taa)",
  color: "Colors (color)",
  deband: "Debanding (deband)",
  grain: "Film grain (grain)",
  vignette: "Dark corners (vignette)",
  colorblind: "Colorblind filter (colorblind)",
  autohdr: "Auto HDR (autohdr)",
  hdrtonemap: "HDR tone mapping (hdrtonemap)",
  hud: "Keep the HUD clean (hud)",
  oled: "OLED protection (oled)",
};

function builtinOf(name: string): string {
  return name.toLowerCase();
}

// the settings most used while playing, of vkPost's own and of the sharpening effect in use
function quickKeys(game: Game): string[] {
  const sharpening = (game.listed ?? game.chain).map(builtinOf).find((name) => name in SHARPENING);
  return [
    ...(sharpening ? [SHARPENING[sharpening]] : []),
    "fpsLimit",
    "performanceTarget",
    "upscale",
    "renderScale",
    "upscaleSharpness",
  ];
}

function QuickSettings({ game, onSend }: { game: Game; onSend: (command: string) => void }) {
  const onSet = (key: string, value: string) => onSend(`set ${key}=${value}`);
  const find = (key: string) => game.settings.find((setting) => setting.key === key);
  const listed = (game.listed ?? []).map(builtinOf);
  const sharpeners = listed.filter((name) => name in SHARPENING);
  const sharpness = find(quickKeys(game)[0]);
  const fpsLimit = find("fpsLimit");
  const target = find("performanceTarget");
  const upscale = find("upscale");
  const renderScale = find("renderScale");
  const upscaleSharpness = find("upscaleSharpness");
  const upscaled = upscale !== undefined && upscale.value !== "off";
  const sharpens = upscaled && ["fsr", "nis", "temporal"].includes(upscale.value);
  if (game.listed === null && game.settings.length === 0) {
    return null;
  }
  return (
    <PanelSection title="Quick settings">
      {game.listed !== null && (
        <PanelSectionRow>
          <ToggleField
            label="Sharpening"
            checked={sharpeners.length > 0}
            onChange={(on: boolean) => (on ? onSend("add cas") : sharpeners.forEach((name) => onSend(`remove ${name}`)))}
          />
        </PanelSectionRow>
      )}
      {sharpness && sharpness.key !== "fpsLimit" && (
        <SettingSliders key={sharpness.key} setting={sharpness} onSet={onSet} look={{ label: "Sharpness" }} />
      )}
      {game.listed !== null && (
        <PanelSectionRow>
          <ToggleField
            label="Keep the HUD clean"
            description="Effects stay off health bars, maps and text"
            checked={listed.includes("hud")}
            onChange={(on: boolean) => onSend(on ? "add hud" : "remove hud")}
          />
        </PanelSectionRow>
      )}
      {fpsLimit && (
        <SettingSliders setting={fpsLimit} onSet={onSet} look={{ label: "Frame rate limit", max: 120, step: 5, off: "No limit", unit: " fps" }} />
      )}
      {target && (
        <SettingSliders
          setting={target}
          onSet={onSet}
          look={{
            label: "Performance mode",
            max: 120,
            step: 5,
            off: "Off",
            unit: " fps",
            description: game.paused.length ? `Left out now: ${game.paused.join(", ")}` : "Leaves out effects below this frame rate",
          }}
        />
      )}
      {upscale && <SettingRow setting={upscale} onSet={onSet} name="Upscaling" choiceNames={UPSCALING_NAMES} />}
      {upscaled && renderScale && (
        <SettingSliders setting={renderScale} onSet={onSet} look={{ label: "Render scale", percent: true, step: 5 }} />
      )}
      {sharpens && upscaleSharpness && <SettingSliders setting={upscaleSharpness} onSet={onSet} look={{ label: "Upscaling sharpness" }} />}
    </PanelSection>
  );
}

function EffectList({ game, onSend }: { game: Game; onSend: (command: string) => void }) {
  if (game.listed === null) {
    return null;
  }
  const listed = game.listed;
  const names = listed.map(builtinOf);
  const label = (name: string) => EFFECT_NAMES[builtinOf(name)] ?? name;
  const missing = Object.keys(EFFECT_NAMES).filter((name) => !names.includes(name));
  return (
    <PanelSection title="Effects">
      <PanelSectionRow>
        <DropdownItem
          label="Add an effect"
          strDefaultLabel="Choose..."
          rgOptions={missing.map((name) => ({ data: name, label: EFFECT_NAMES[name] }))}
          selectedOption={undefined}
          onChange={(option) => onSend(`add ${option.data}`)}
        />
      </PanelSectionRow>
      {listed.length > 0 && (
        <PanelSectionRow>
          <DropdownItem
            label="Remove an effect"
            strDefaultLabel="Choose..."
            rgOptions={listed.map((name) => ({ data: name, label: label(name) }))}
            selectedOption={undefined}
            onChange={(option) => onSend(`remove ${option.data}`)}
          />
        </PanelSectionRow>
      )}
    </PanelSection>
  );
}

function GameSettings({ game, onSend }: { game: Game; onSend: (command: string) => void }) {
  // the ones of the quick settings aren't here again
  const quick = quickKeys(game);
  const settings = game.settings.filter((setting) => !quick.includes(setting.key));
  if (settings.length === 0 && game.changed.length === 0) {
    return null;
  }
  const onSet = (key: string, value: string) => onSend(`set ${key}=${value}`);
  const rows: ReactElement[] = [];
  let effect = "";
  for (const setting of settings) {
    if (setting.effect !== effect) {
      effect = setting.effect;
      rows.push(
        <PanelSectionRow key={`effect-${effect}`}>
          <Field label={<span style={{ color: VKPOST_LIGHT_RED, fontWeight: "bold" }}>{effect}</span>} />
        </PanelSectionRow>,
      );
    }
    rows.push(<SettingRow key={setting.key} setting={setting} onSet={onSet} />);
  }
  return (
    <PanelSection title="All settings">
      {rows}
      {game.changed.length > 0 && (
        <>
          <PanelSectionRow>
            <ButtonItem layout="below" onClick={() => onSend("save")}>
              Save to the config
            </ButtonItem>
          </PanelSectionRow>
          <PanelSectionRow>
            <ButtonItem layout="below" onClick={() => onSend("reset")}>
              Undo the changes
            </ButtonItem>
          </PanelSectionRow>
        </>
      )}
    </PanelSection>
  );
}

function GameControls({ game, onSend }: { game: Game; onSend: (command: string) => void }) {
  // the settings outside of the presets are "default"
  const presetOptions = [{ data: "", label: "Default" }, ...game.presets.map((name) => ({ data: name, label: name }))];
  return (
    <PanelSection title={`${game.app} (${apiName(game.api)})`}>
      <PanelSectionRow>
        <ToggleField
          label="Effects"
          description={game.chain.length ? game.chain.join(", ") : "no effects"}
          checked={game.effects}
          onChange={(on: boolean) => onSend(on ? "on" : "off")}
        />
      </PanelSectionRow>
      {game.presets.length > 0 && (
        <>
          <PanelSectionRow>
            <DropdownItem
              label="Preset"
              rgOptions={presetOptions}
              selectedOption={game.preset}
              onChange={(option) => onSend(option.data ? `preset ${option.data}` : "preset default")}
            />
          </PanelSectionRow>
          <PanelSectionRow>
            <ButtonItem layout="below" onClick={() => onSend("preset next")}>
              Next preset
            </ButtonItem>
          </PanelSectionRow>
        </>
      )}
      <PanelSectionRow>
        <ToggleField
          label="Before/after view"
          checked={game.split}
          onChange={(on: boolean) => onSend(on ? "split on" : "split off")}
        />
      </PanelSectionRow>
      <PanelSectionRow>
        <ToggleField
          label="GPU times"
          checked={game.timings}
          onChange={(on: boolean) => onSend(on ? "timings on" : "timings off")}
        />
      </PanelSectionRow>
      <PanelSectionRow>
        <ButtonItem layout="below" onClick={() => onSend("screenshot")}>
          Screenshot
        </ButtonItem>
      </PanelSectionRow>
      <PanelSectionRow>
        <ButtonItem layout="below" onClick={() => onSend("reload")}>
          Reload the config
        </ButtonItem>
      </PanelSectionRow>
    </PanelSection>
  );
}

function GameView({ game, onSend }: { game: Game; onSend: (command: string) => void }) {
  return (
    <>
      <GameControls game={game} onSend={onSend} />
      <QuickSettings game={game} onSend={onSend} />
      <EffectList game={game} onSend={onSend} />
      <GameSettings game={game} onSend={onSend} />
    </>
  );
}

function Content() {
  const [games, setGames] = useState<Game[] | undefined>();

  const refresh = useCallback(async () => {
    try {
      setGames(await status());
    } catch (error) {
      console.error("vkPost: status failed", error);
      setGames([]);
    }
  }, []);

  // what the games show changes from the keyboard and the config too, so it is read again every second
  useEffect(() => {
    refresh();
    const timer = window.setInterval(refresh, 1000);
    return () => window.clearInterval(timer);
  }, [refresh]);

  if (games === undefined) {
    return null;
  }
  if (games.length === 0) {
    return (
      <PanelSection>
        <PanelSectionRow>
          <Field
            label="No game with vkPost is running"
            description="Start a game with vkpost %command% (or ENABLE_VKPOST=1 %command%) in its launch options."
          />
        </PanelSectionRow>
      </PanelSection>
    );
  }
  return (
    <>
      {games.map((game) => (
        <GameView
          key={game.id}
          game={game}
          onSend={async (command) => {
            await send(game.id, command);
            await refresh();
          }}
        />
      ))}
    </>
  );
}

export default definePlugin(() => ({
  name: "vkPost",
  titleView: (
    <div className={staticClasses.Title} style={{ display: "flex", alignItems: "center", gap: "0.4em" }}>
      <VkPostArrow />
      vkPost
    </div>
  ),
  content: <Content />,
  icon: <VkPostArrow />,
  onDismount() {},
}));

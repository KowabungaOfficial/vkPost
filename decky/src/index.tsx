// vkPost's Decky plugin: the effects of the games that run with vkPost (vkpost %command% or ENABLE_VKPOST=1), from the
// Quick Access menu: on and off, presets, the before/after view, GPU times, screenshots, reloading the config, and the
// settings of the effects in use, changed with sliders while the game runs and saved into the config.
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

// one or more sliders (a vector has one per component); what was moved last is kept for a moment, so that the status
// read every second doesn't move the slider back before the game took the value
function SettingSliders({ setting, onSet }: { setting: Setting; onSet: (key: string, value: string) => void }) {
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
            label={setting.label + (setting.components > 1 ? " " + "xyzw"[component] : "") + (setting.changed ? " *" : "")}
            value={value}
            min={setting.min}
            max={setting.max}
            step={setting.step > 0 ? setting.step : 0.01}
            showValue
            editableValue
            onChange={(v: number) => change(component, v)}
          />
        </PanelSectionRow>
      ))}
    </>
  );
}

function SettingRow({ setting, onSet }: { setting: Setting; onSet: (key: string, value: string) => void }) {
  const label = setting.label + (setting.changed ? " *" : "");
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
          rgOptions={setting.choices.map((choice) => ({ data: choice, label: choice }))}
          selectedOption={selected}
          onChange={(option) => onSet(setting.key, byIndex ? String(setting.choices.indexOf(option.data)) : option.data)}
        />
      </PanelSectionRow>
    );
  }
  return <SettingSliders setting={setting} onSet={onSet} />;
}

function GameSettings({ game, onSend }: { game: Game; onSend: (command: string) => void }) {
  if (game.settings.length === 0) {
    return null;
  }
  const onSet = (key: string, value: string) => onSend(`set ${key}=${value}`);
  const rows: ReactElement[] = [];
  let effect = "";
  for (const setting of game.settings) {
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
    <PanelSection title="Settings">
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

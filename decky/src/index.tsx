// vkPost's Decky plugin: the effects of the games that run with vkPost (vkpost %command% or ENABLE_VKPOST=1), from the
// Quick Access menu: on and off, presets, the before/after view, GPU times, screenshots and reloading the config.
import {
  ButtonItem,
  DropdownItem,
  Field,
  PanelSection,
  PanelSectionRow,
  ToggleField,
  staticClasses,
} from "@decky/ui";
import { callable, definePlugin } from "@decky/api";
import { useCallback, useEffect, useState } from "react";
import { FaSlidersH } from "react-icons/fa";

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
}

const status = callable<[], Game[]>("status");
const send = callable<[gameId: string, command: string], boolean>("send");

function apiName(api: string): string {
  return api === "vulkan" ? "Vulkan" : api === "opengl" ? "OpenGL" : api;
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
        <GameControls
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
  titleView: <div className={staticClasses.Title}>vkPost</div>,
  content: <Content />,
  icon: <FaSlidersH />,
  onDismount() {},
}));

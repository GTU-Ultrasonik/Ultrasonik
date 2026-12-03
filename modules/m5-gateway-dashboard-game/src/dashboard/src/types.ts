// Messages of the gateway <-> browser protocol (shared/contract/protocol.md, section 5).

export interface Parameter {
  name: string;
  owner: "m2" | "m3" | "m4";
  min: number;
  max: number;
  step: number;
  default: number;
  unit: string;
  label: string;
  display?: { unit: string; scale: number };
  help?: { what: string; up?: string; down?: string };
}

export interface RigMsg {
  type: string;
  src: string;
  session: number;
  t: number;
  [key: string]: unknown;
}

export interface Hello {
  ws: "hello";
  client: number;
  contract: string;
  replay: boolean;
  controller: number | null;
  params: Record<string, number | null>;
  parameters: Parameter[];
  read_only: { name: string; owner: string; value: number }[];
  modes: string[];
  rx: number;
}

export interface DataFrame {
  ws: "data";
  items: { rx: number; msg: RigMsg }[];
}

export interface EventFrame {
  ws: "event";
  rx: number;
  msg: RigMsg;
}

export interface CmdState {
  ws: "cmd_state";
  client_req: number;
  client?: number;
  state: "pending" | "confirmed" | "refused" | "unconfirmed";
  reason?: string;
  cmd?: string;
  param?: string | null;
  value?: number | null;
  mode?: string | null;
  applied?: number | null;
  previous?: number | null;
}

export type ServerFrame =
  | Hello
  | DataFrame
  | EventFrame
  | CmdState
  | { ws: "control"; controller: number | null }
  | { ws: "error"; reason: string }
  | { ws: "pong"; rx: number };

export interface Marker {
  x: number; // gateway time, s
  label: string;
}

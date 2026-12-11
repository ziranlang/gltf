import "./gltf.c";
import "./json.c";
import { zx_gltf_inspect } from "./inspect.c";

// glTF 2.0 and VRM models. The reader is C (gltf.c); renderers use gltf.h
// directly. This entry inspects a model's bytes: whether it reads, what it
// holds, and its VRM humanoid bones and meta.

export interface VrmSummary {
  /** 0 for VRM 0.x, 1 for VRM 1.0, -1 for a plain glTF model. */
  version: number;
  /** Node index per humanoid bone name ("hips", "leftUpperArm", ...). */
  bones: Record<string, number>;
  title: string;
  author: string;
  license: string;
  blinkTargets: number;
}

export type ModelSummary =
  | { ok: false; error: string }
  | {
      ok: true;
      meshes: number;
      nodes: number;
      skins: number;
      joints: number;
      materials: number;
      images: number;
      vrm: VrmSummary;
    };

export const inspect: (bytes: number[]) => ModelSummary = (bytes: number[]) =>
  zx_gltf_inspect(bytes) as ModelSummary;

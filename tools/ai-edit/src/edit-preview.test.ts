import assert from "node:assert/strict";
import { test } from "node:test";

import { type ControlCall } from "./control-client.js";
import { type EditIntent, type EditOperation, intentSchema } from "./edit-intent.js";
import { formatReview, inspectEdit, previewIntent } from "./edit-preview.js";

const current = {
  projectId: "song", generation: "open-song", revision: "12", commandVersion: 1,
  selectedTrackId: "lead", selectedClipIds: ["intro"],
};
const tracks = {
  lead: { name: "리드 보컬", gainDb: -6, muted: false, solo: false },
  backing: { name: "코러스 보컬", gainDb: -12, muted: false, solo: false },
  bass: { name: "베이스", gainDb: 0, muted: true, solo: true },
  altBass: { name: "베이스", gainDb: -2, muted: false, solo: false },
};
const clips = {
  intro: { trackId: "lead", positionTicks: "0", gainDb: -1 },
  chorus: { trackId: "lead", positionTicks: "3840", gainDb: -4 },
};

function fixture() {
  const calls: Array<{ method: string; params: object }> = [];
  let revision = current.revision;
  const call: ControlCall = async (method, params) => {
    calls.push({ method, params });
    const status = { ...current, revision };
    if (method === "context.get") {
      if ("section" in params && params.section === "tracks") return { ...status, data: tracks };
      if ("section" in params && params.section === "audioClips") return { ...status, data: clips };
      return status;
    }

    assert.equal(method, "edit.preview");
    assert.ok("commands" in params && Array.isArray(params.commands));
    const changes = new Map<string, { path: string; before: object; after: object }>();
    for (const { name, args } of params.commands) {
      const clip = name.startsWith("audio.");
      const id = clip ? args.clipId : args.trackId;
      const path = `${clip ? "audioClips" : "tracks"}/${id}`;
      const before = clip ? clips[id as keyof typeof clips] : tracks[id as keyof typeof tracks];
      changes.set(path, { path, before, after: { ...(changes.get(path)?.after ?? before), ...args } });
    }
    return { ok: true, changesTruncated: false, changes: [...changes.values()] };
  };
  return { call, calls, advance: () => { revision = "13"; } };
}

const operation = (action: EditOperation["action"], value: EditOperation["value"] = null,
  name: string | null = null, target: EditOperation["target"] = "track"): EditOperation =>
  ({ action, value, target, reference: name === null ? "selected" : "named", name });

const operations = (...items: EditOperation[]): EditIntent => ({ kind: "operations", message: "", operations: items });

const cases: Array<[string, EditIntent, string]> = [
  ["선택한 보컬을 3dB 내려줘", operations(operation("adjust_gain", -3)), "-6 dB → -9 dB"],
  ["현재 선택 트랙을 -3dB로", operations(operation("set_gain", -3)), "-6 dB → -3 dB"],
  ["선택 트랙을 3dB 올려", operations(operation("adjust_gain", 3)), "-6 dB → -3 dB"],
  ["리드 보컬 -8dB로 맞춰", operations(operation("set_gain", -8, "리드 보컬")), "-6 dB → -8 dB"],
  ["코러스 볼륨 2dB 낮춰", operations(operation("adjust_gain", -2, "코러스")), "-12 dB → -14 dB"],
  ["선택한 트랙 게인 얼마야", operations(operation("read")), "게인 -6 dB"],
  ["코러스 보컬 현재 값", operations(operation("read", null, "코러스 보컬")), "코러스 보컬 · 게인 -12 dB"],
  ["선택 트랙 음소거", operations(operation("set_mute", true)), "음소거 꺼짐 → 켜짐"],
  ["코러스 보컬 음소거", operations(operation("set_mute", true, "코러스 보컬")), "코러스 보컬 · 음소거"],
  ["리드 보컬 음소거 풀어", operations(operation("set_mute", false, "리드 보컬")), "변경할 값이 없습니다"],
  ["선택 트랙만 재생", operations(operation("set_solo", true)), "솔로 꺼짐 → 켜짐"],
  ["코러스 보컬 솔로 켜줘", operations(operation("set_solo", true, "코러스 보컬")), "코러스 보컬 · 솔로"],
  ["코러스 보컬 솔로 꺼줘", operations(operation("set_solo", false, "코러스 보컬")), "변경할 값이 없습니다"],
  ["선택한 오디오 클립 4dB 내려줘", operations(operation("adjust_gain", -4, null, "audio_clip")), "-1 dB → -5 dB"],
  ["선택 클립 -3dB로", operations(operation("set_gain", -3, null, "audio_clip")), "-1 dB → -3 dB"],
  ["선택 클립 게인 알려줘", operations(operation("read", null, null, "audio_clip")), "오디오 클립 · 게인 -1 dB"],
  ["코러스 트랙 음소거하고 리드 트랙을 1dB 올려", operations(operation("set_mute", true, "코러스"), operation("adjust_gain", 1, "리드")), "-6 dB → -5 dB"],
  ["선택 트랙 -6dB로 유지", operations(operation("set_gain", -6)), "변경할 값이 없습니다"],
  ["베이스 볼륨 알려줘", operations(operation("read", null, "베이스")), "어느 항목"],
  ["보컬을 3dB 내려", operations(operation("adjust_gain", -3, "보컬")), "어느 항목"],
  ["리드 보컬 트랙의 오디오 클립을 낮춰", operations(operation("adjust_gain", -2, "리드 보컬", "audio_clip")), "어느 항목"],
  ["스트링 트랙 솔로 켜", operations(operation("set_solo", true, "스트링")), "대상 트랙을 찾지 못했습니다"],
  ["기타 클립 2dB 내려", operations(operation("adjust_gain", -2, "기타", "audio_clip")), "대상 오디오 클립을 찾지 못했습니다"],
  ["보컬 볼륨 좀 내려", { kind: "clarify", message: "몇 dB 내릴까요?", operations: [] }, "몇 dB 내릴까요?"],
  ["3dB 줄여줘", { kind: "clarify", message: "어떤 트랙이나 클립을 줄일까요?", operations: [] }, "어떤 트랙"],
  ["드럼 트랙 삭제해", { kind: "unsupported", message: "트랙 삭제는 지원 범위 밖이에요.", operations: [] }, "지원 범위"],
  ["마스터에 컴프레서를 넣어", { kind: "unsupported", message: "효과 변경은 지원 범위 밖이에요.", operations: [] }, "지원 범위"],
  ["현재 곡을 원격으로 보내", { kind: "unsupported", message: "원격 전송은 지원 범위 밖이에요.", operations: [] }, "지원 범위"],
  ["음소거 켜면서 솔로 켜줘", operations(operation("set_mute", true), operation("set_solo", true)), "솔로 꺼짐 → 켜짐"],
  ["볼륨을 두 번 바꿔줘", operations(operation("set_gain", 2), operation("adjust_gain", -5)), "같은 값은 한 번만"],
];

for (const [text, interpreted, expected] of cases) {
  test(text, async () => {
    const { call, calls } = fixture();
    const review = await inspectEdit({ call, interpret: async () => interpreted, text });
    assert.ok(formatReview(review).includes(expected));
    assert.equal(calls.some(({ method }) => method === "edit.apply"), false);

    for (const request of calls.filter(({ method }) => method === "edit.preview"))
      assert.ok("prepare" in request.params && request.params.prepare === false);
  });
}

test("only approved choices are accepted and a new revision discards the choice", async () => {
  const { call, advance } = fixture();
  const review = await inspectEdit({ call, text: "보컬을 3dB 내려", interpret: async () => operations(operation("adjust_gain", -3, "보컬")) });
  assert.equal(review.kind, "choice");
  await assert.rejects(previewIntent({ call, choice: { ...review.choice, selected: { 0: "bass" } } }), { code: "invalid_target" });

  const lead = await previewIntent({ call, choice: { ...review.choice, selected: { 0: "lead" } } });
  assert.match(formatReview(lead), /리드 보컬.*-6 dB → -9 dB/);
  advance();
  await assert.rejects(previewIntent({ call, choice: review.choice }), { code: "stale_revision" });
});

test("locally rejects well-formed output with a wrong unit or unsupported operation", () => {
  assert.equal(intentSchema.safeParse(operations(operation("set_gain", true))).success, false);
  assert.equal(intentSchema.safeParse(operations(operation("set_mute", true, null, "audio_clip"))).success, false);
  assert.equal(intentSchema.safeParse(operations(operation("read"), operation("adjust_gain", -3))).success, false);
});

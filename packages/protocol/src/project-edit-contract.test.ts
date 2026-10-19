import { describe, expect, test } from "vitest";
import fixture from "./fixtures/project-v1.json";
import {
  projectDocumentSchema,
  type ProjectDocument,
} from "./project-document";
import { validateProjectEdit, type ProjectEdit } from "./project-edit-contract";

const patternEdit: ProjectEdit["operations"][number] = {
  type: "pad.setPattern",
  padId: "pad-kick",
  pattern: [{ step: 4, velocity: 0.75 }],
};

function createCommand(changes: Partial<ProjectEdit> = {}): ProjectEdit {
  return {
    format: "ayotbi.edit",
    schemaVersion: 1,
    commandId: "edit-1",
    projectId: fixture.id,
    expectedRevision: fixture.revision,
    source: "direct",
    operations: [patternEdit],
    ...changes,
  };
}

describe("프로젝트 편집 사전 검사", () => {
  test.each(["direct", "ai", "candidate"] as const)(
    "%s 편집에 같은 대상·리비전 검사를 적용한다",
    (source) => {
      const command = createCommand({ source });
      expect(validateProjectEdit({ document: fixture, command })).toEqual({
        ok: true,
        command,
      });
    },
  );

  test.each([
    [{ projectId: "other-project" }, "PROJECT_MISMATCH"],
    [{ expectedRevision: 6 }, "REVISION_CONFLICT"],
    [{ expectedRevision: 8 }, "REVISION_CONFLICT"],
    [{ operations: [] }, "INVALID_COMMAND"],
    [
      { operations: Array.from({ length: 129 }, () => patternEdit) },
      "INVALID_COMMAND",
    ],
    [
      { operations: [{ ...patternEdit, padId: "missing" }] },
      "TARGET_NOT_FOUND",
    ],
    [
      {
        operations: [
          {
            type: "plugin.setParameter",
            instanceId: "plugin-fx",
            parameterId: "missing",
            value: 0.2,
          },
        ],
      },
      "TARGET_NOT_FOUND",
    ],
    [
      {
        operations: [
          {
            type: "clip.setPlacement",
            clipId: "clip-audio",
            startTick: 30719,
            lengthTicks: 2,
          },
        ],
      },
      "INVALID_RANGE",
    ],
    [
      {
        operations: [
          {
            type: "pad.setSample",
            padId: "pad-kick",
            region: { ...fixture.pads[0]!.region, endFrame: 48001 },
          },
        ],
      },
      "INVALID_RANGE",
    ],
    [
      {
        operations: [
          {
            type: "pad.setSample",
            padId: "pad-kick",
            region: { ...fixture.pads[0]!.region, assetId: "missing" },
          },
        ],
      },
      "TARGET_NOT_FOUND",
    ],
    [
      { operations: [{ type: "shell.execute", path: "/private" }] },
      "INVALID_COMMAND",
    ],
  ])("잘못된 묶음을 부수 효과 없이 거절한다: %j", (change, code) => {
    const document = structuredClone(fixture);
    const original = JSON.stringify(document);
    expect(
      validateProjectEdit({
        document,
        command: { ...createCommand(), ...(change as object) },
      }),
    ).toMatchObject({ ok: false, code });
    expect(JSON.stringify(document)).toBe(original);
  });

  test("복합 명령의 뒤쪽 실패도 전체 사전 검사 실패로 반환한다", () => {
    const document = structuredClone(fixture);
    const original = structuredClone(document);
    const command = createCommand({
      operations: [patternEdit, { ...patternEdit, padId: "missing" }],
    });
    expect(validateProjectEdit({ document, command })).toEqual({
      ok: false,
      code: "TARGET_NOT_FOUND",
      operationIndex: 1,
    });
    expect(document).toEqual(original);
  });

  test("리비전 정수 한도에서 새 편집을 허용하지 않는다", () => {
    const document = { ...fixture, revision: Number.MAX_SAFE_INTEGER };
    expect(
      validateProjectEdit({
        document,
        command: createCommand({ expectedRevision: document.revision }),
      }),
    ).toMatchObject({ ok: false, code: "REVISION_EXHAUSTED" });
  });

  test.each(["direct", "ai", "candidate"] as const)(
    "잠긴 패드의 샘플과 패턴을 %s에서 변경하지 못한다",
    (source) => {
      const document: ProjectDocument = projectDocumentSchema.parse(fixture);
      document.locks = [{ type: "pad", id: "pad-kick" }];
      for (const operation of [
        patternEdit,
        {
          type: "pad.setSample" as const,
          padId: "pad-kick",
          region: document.pads[0]!.region,
        },
      ]) {
        expect(
          validateProjectEdit({
            document,
            command: createCommand({ source, operations: [operation] }),
          }),
        ).toMatchObject({ ok: false, code: "LOCKED" });
      }
    },
  );

  test("패드 잠금은 상위 믹서·플러그인·템포를 통한 우회도 차단한다", () => {
    const document: ProjectDocument = projectDocumentSchema.parse(fixture);
    document.locks = [{ type: "pad", id: "pad-kick" }];
    const operations: ProjectEdit["operations"] = [
      {
        type: "track.setMix",
        trackId: "track-pads",
        gain: 0.1,
        pan: 0,
        muted: false,
        solo: false,
      },
      {
        type: "plugin.setParameter",
        instanceId: "plugin-fx",
        parameterId: "mix",
        value: 0.1,
      },
      { type: "plugin.setBypass", instanceId: "plugin-fx", bypassed: true },
      { type: "project.setTempo", tempoBpm: 120 },
    ];
    for (const operation of operations)
      expect(
        validateProjectEdit({
          document,
          command: createCommand({ operations: [operation] }),
        }),
      ).toMatchObject({ ok: false, code: "LOCKED" });
    expect(
      validateProjectEdit({
        document,
        command: createCommand({
          operations: [
            {
              type: "clip.setPlacement",
              clipId: "clip-audio",
              startTick: 960,
              lengthTicks: 3840,
            },
          ],
        }),
      }).ok,
    ).toBe(true);
  });

  test("트랙 잠금은 자식 패드, 클립 잠금은 해당 클립을 보호한다", () => {
    const document = projectDocumentSchema.parse(fixture);
    document.locks = [
      { type: "track", id: "track-pads" },
      { type: "clip", id: "clip-audio" },
    ];
    expect(
      validateProjectEdit({ document, command: createCommand() }),
    ).toMatchObject({ ok: false, code: "LOCKED" });
    expect(
      validateProjectEdit({
        document,
        command: createCommand({
          operations: [
            {
              type: "clip.setPlacement",
              clipId: "clip-audio",
              startTick: 0,
              lengthTicks: 960,
            },
          ],
        }),
      }),
    ).toMatchObject({ ok: false, code: "LOCKED" });
  });

  test("다른 트랙의 솔로 변경으로 잠긴 패드의 소리를 끄지 못한다", () => {
    const document = projectDocumentSchema.parse(fixture);
    document.locks = [{ type: "pad", id: "pad-kick" }];
    const command = createCommand({
      operations: [
        {
          type: "track.setMix",
          trackId: "track-audio",
          gain: 0.5,
          pan: 0,
          muted: false,
          solo: true,
        },
      ],
    });
    expect(validateProjectEdit({ document, command })).toMatchObject({
      ok: false,
      code: "LOCKED",
    });
  });

  test("잠금 해제는 직접 요청한 별도 명령만 허용한다", () => {
    const document = projectDocumentSchema.parse(fixture);
    document.locks = [{ type: "pad", id: "pad-kick" }];
    const unlock: ProjectEdit["operations"][number] = {
      type: "lock.set",
      target: document.locks[0]!,
      locked: false,
    };
    expect(
      validateProjectEdit({
        document,
        command: createCommand({ operations: [unlock] }),
      }).ok,
    ).toBe(true);
    for (const source of ["ai", "candidate"] as const)
      expect(
        validateProjectEdit({
          document,
          command: createCommand({ source, operations: [unlock] }),
        }),
      ).toMatchObject({ ok: false, code: "EXPLICIT_LOCK_CHANGE_REQUIRED" });
    expect(
      validateProjectEdit({
        document,
        command: createCommand({ operations: [unlock, patternEdit] }),
      }),
    ).toMatchObject({ ok: false, code: "EXPLICIT_LOCK_CHANGE_REQUIRED" });
  });
});

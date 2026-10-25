import { z } from "zod";
import { BRIDGE_URL } from "@ayotbi/protocol";
import { BridgeRequestError } from "./bridge-remotes";

const MAXIMUM_BYTES = 64 * 1024 * 1024;
const CHUNK_BYTES = 64 * 1024;
const progressSchema = z.strictObject({
  uploadId: z.string(),
  receivedBytes: z.number().int().min(0).max(MAXIMUM_BYTES),
});
const assetSchema = z.strictObject({
  assetId: z.string().regex(/^[a-f0-9]{64}$/),
  name: z.string(),
  byteLength: z.number().int().positive().max(MAXIMUM_BYTES),
});

function toBase64(bytes: Uint8Array) {
  let characters = "";
  for (const byte of bytes) characters += String.fromCharCode(byte);
  return btoa(characters);
}

export function createSampleUploader({
  fetchRequest = fetch,
  createUploadId = () => crypto.randomUUID(),
}: {
  fetchRequest?: typeof fetch;
  createUploadId?: () => string;
} = {}) {
  async function post(path: string, token: string, body: unknown) {
    // 전송 재시도는 같은 업로드 ID와 조각 위치를 사용한다.
    let response: Response;
    const request = () =>
      fetchRequest(`${BRIDGE_URL}${path}`, {
        method: "POST",
        headers: {
          "Content-Type": "application/json",
          Authorization: `Bearer ${token}`,
        },
        body: JSON.stringify(body),
        signal: AbortSignal.timeout(6000),
        credentials: "omit",
        cache: "no-store",
        referrerPolicy: "no-referrer",
      });
    try {
      response = await request();
    } catch {
      response = await request();
    }
    const result: unknown = await response.json();
    if (!response.ok) {
      const error = z
        .object({ code: z.string(), message: z.string() })
        .safeParse(result);
      throw new BridgeRequestError(
        response.status,
        error.success ? error.data.code : "UPLOAD_FAILED",
        error.success ? error.data.message : "파일 전송을 완료하지 못했습니다.",
      );
    }
    return result;
  }

  return {
    async upload({
      token,
      file,
      onProgress,
    }: {
      token: string;
      file: File;
      onProgress: (progress: number) => void;
    }) {
      if (
        !file.name.toLowerCase().endsWith(".wav") ||
        file.name.length > 255 ||
        /[/\\]/.test(file.name) ||
        file.size <= 0 ||
        file.size > MAXIMUM_BYTES
      )
        throw new BridgeRequestError(
          400,
          "INVALID_UPLOAD",
          "64MB 이하 WAV 파일 하나를 선택해 주세요.",
        );
      const contents = await file.arrayBuffer();
      const checksum = await crypto.subtle.digest("SHA-256", contents);
      const sha256 = Array.from(new Uint8Array(checksum), (byte) =>
        byte.toString(16).padStart(2, "0"),
      ).join("");
      const uploadId = createUploadId();
      const path = `/assets/uploads/${encodeURIComponent(uploadId)}`;
      let completed = false;
      try {
        const initial = progressSchema.parse(
          await post("/assets/uploads", token, {
            uploadId,
            name: file.name,
            byteLength: file.size,
            sha256,
          }),
        );
        if (initial.uploadId !== uploadId || initial.receivedBytes > file.size)
          throw new Error("파일 전송 식별자 또는 위치 불일치");
        let offset = initial.receivedBytes;
        while (offset < file.size) {
          const end = Math.min(offset + CHUNK_BYTES, file.size);
          const progress = progressSchema.parse(
            await post(`${path}/chunks`, token, {
              offset,
              dataBase64: toBase64(
                new Uint8Array(contents, offset, end - offset),
              ),
            }),
          );
          if (progress.uploadId !== uploadId || progress.receivedBytes !== end)
            throw new Error("파일 조각 전송 위치 불일치");
          offset = end;
          onProgress(Math.round((offset / file.size) * 100));
        }
        const asset = assetSchema.parse(
          await post(`${path}/complete`, token, {}),
        );
        if (asset.assetId !== sha256 || asset.byteLength !== file.size)
          throw new Error("파일 전송 무결성 확인 실패");
        completed = true;
        return asset;
      } finally {
        if (!completed) {
          try {
            await post(`${path}/cancel`, token, {});
          } catch {
            // 연결이 끊기면 브리지가 만료 시간 또는 재시작 시 임시 파일을 지운다.
          }
        }
      }
    },
  };
}

export type SampleUploader = ReturnType<typeof createSampleUploader>;

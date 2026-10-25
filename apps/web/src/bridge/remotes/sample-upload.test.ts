import { describe, expect, test, vi } from "vitest";
import { createSampleUploader } from "./sample-upload";

async function sha256(contents: ArrayBuffer) {
  return Array.from(
    new Uint8Array(await crypto.subtle.digest("SHA-256", contents)),
    (byte) => byte.toString(16).padStart(2, "0"),
  ).join("");
}

describe("로컬 WAV 분할 전송", () => {
  test("인증된 로컬 연결로 순서대로 보내고 완료 응답을 해시와 크기로 검증한다", async () => {
    const contents = new Uint8Array(65539).fill(72);
    const file = new File([contents], "내 샘플.wav");
    const checksum = await sha256(contents.buffer);
    const requests: { path: string; body: Record<string, unknown> }[] = [];
    const fetchRequest = vi.fn<typeof fetch>(async (url, options) => {
      expect(options?.headers).toEqual({
        "Content-Type": "application/json",
        Authorization: "Bearer private-token",
      });
      expect(options?.credentials).toBe("omit");
      const path = new URL(String(url)).pathname;
      expect(new URL(String(url)).origin).toBe("http://127.0.0.1:45821");
      const body = JSON.parse(String(options?.body)) as Record<string, unknown>;
      requests.push({ path, body });
      if (path.endsWith("/complete"))
        return Response.json({
          assetId: checksum,
          name: file.name,
          byteLength: file.size,
        });
      const receivedBytes = path.endsWith("/chunks")
        ? Number(body.offset) + atob(String(body.dataBase64)).length
        : 0;
      return Response.json({ uploadId: "upload-1", receivedBytes });
    });
    const progress = vi.fn();
    const uploader = createSampleUploader({
      fetchRequest,
      createUploadId: () => "upload-1",
    });
    const asset = await uploader.upload({
      token: "private-token",
      file,
      onProgress: progress,
    });
    expect(asset.assetId).toBe(checksum);
    expect(requests.map((request) => request.path)).toEqual([
      "/assets/uploads",
      "/assets/uploads/upload-1/chunks",
      "/assets/uploads/upload-1/chunks",
      "/assets/uploads/upload-1/complete",
    ]);
    expect(requests[0]?.body).toMatchObject({
      sha256: checksum,
      byteLength: 65539,
    });
    expect(requests[1]?.body.offset).toBe(0);
    expect(requests[2]?.body.offset).toBe(65536);
    expect(progress).toHaveBeenLastCalledWith(100);
  });

  test("조각 응답 유실은 동일한 위치와 내용으로 재전송한다", async () => {
    const file = new File([new Uint8Array([1, 2, 3])], "sample.wav");
    const checksum = await sha256(await file.arrayBuffer());
    const chunks: unknown[] = [];
    const fetchRequest = vi.fn<typeof fetch>(async (url, options) => {
      const path = new URL(String(url)).pathname;
      const body: unknown = JSON.parse(String(options?.body));
      if (path.endsWith("/chunks")) {
        chunks.push(body);
        if (chunks.length === 1) throw new TypeError("lost response");
        return Response.json({ uploadId: "upload-1", receivedBytes: 3 });
      }
      if (path.endsWith("/complete"))
        return Response.json({
          assetId: checksum,
          name: file.name,
          byteLength: 3,
        });
      return Response.json({ uploadId: "upload-1", receivedBytes: 0 });
    });
    await createSampleUploader({
      fetchRequest,
      createUploadId: () => "upload-1",
    }).upload({
      token: "token",
      file,
      onProgress: () => {},
    });
    expect(chunks).toHaveLength(2);
    expect(chunks[0]).toEqual(chunks[1]);
  });

  test("완료 응답 해시가 다르면 적용 가능한 자산으로 반환하지 않는다", async () => {
    const file = new File([new Uint8Array([1])], "sample.wav");
    const fetchRequest = vi.fn<typeof fetch>(async (url) => {
      const path = new URL(String(url)).pathname;
      if (path.endsWith("/complete"))
        return Response.json({
          assetId: "0".repeat(64),
          name: file.name,
          byteLength: 1,
        });
      if (path.endsWith("/cancel")) return Response.json({ cancelled: true });
      return Response.json({
        uploadId: "upload-1",
        receivedBytes: path.endsWith("/chunks") ? 1 : 0,
      });
    });
    await expect(
      createSampleUploader({
        fetchRequest,
        createUploadId: () => "upload-1",
      }).upload({
        token: "token",
        file,
        onProgress: () => {},
      }),
    ).rejects.toThrow("무결성");
    expect(fetchRequest).toHaveBeenLastCalledWith(
      "http://127.0.0.1:45821/assets/uploads/upload-1/cancel",
      expect.anything(),
    );
  });

  test("크기나 확장자가 잘못된 파일은 전송하지 않는다", async () => {
    const fetchRequest = vi.fn<typeof fetch>();
    const uploader = createSampleUploader({ fetchRequest });
    for (const file of [
      new File([], "empty.wav"),
      new File(["content"], "script.js"),
    ]) {
      await expect(
        uploader.upload({ token: "token", file, onProgress: () => {} }),
      ).rejects.toThrow("WAV");
    }
    expect(fetchRequest).not.toHaveBeenCalled();
  });
});

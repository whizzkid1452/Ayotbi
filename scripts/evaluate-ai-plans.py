#!/usr/bin/env python3
"""고정 합성 맥락의 AI 계획 평가. 기본 실행은 네트워크 요청을 하지 않는다."""
import argparse
from datetime import datetime, timezone
from decimal import Decimal, InvalidOperation
import hashlib
import http.client
import json
import math
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time
from urllib.parse import urlsplit
import uuid

ROOT = Path(__file__).resolve().parents[1]
CORPUS = ROOT / "apps/ai-plan-api/evals/korean-edit-150.json"
MODEL = "gpt-5.4-mini-2026-03-17"
SCORING_VERSION = "exact-operation-or-abstain-v1"
BASELINE_VERSION = "synthetic-audio-v1"
RESERVATION_USD = Decimal("0.10")
MAX_RESPONSE_BYTES = 1024 * 1024
OPERATION_KEYS = {
    "output.setGain": {"type", "value"},
    "sequence.setTempo": {"type", "tempoBpm"},
    "sequence.setStep": {"type", "padIndex", "step", "velocity"},
    "mixer.setTrack": {"type", "trackIndex", "gain", "pan", "muted", "solo"},
    "sample.setEdits": {"type", "edits"},
}
EDIT_KEYS = {"startFrame", "endFrame", "gain", "reversed", "pitchSemitones", "timeStretch", "fadeInFrames", "fadeOutFrames"}
SENSITIVE = re.compile(r"file://|data:audio|(?:^|\s)(?:~/|/[A-Za-z0-9_.-]+/)|[A-Za-z]:\\|\bBearer\s|\bsk-[A-Za-z0-9_-]+|-----BEGIN|[A-Za-z0-9+/]{120,}={0,2}", re.M)


class EvaluationError(Exception):
    """메시지에는 입력/서버 응답/인증 정보를 포함하지 않는다."""


def digest(value):
    return hashlib.sha256(value).hexdigest()


def encoded(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(",", ":"), allow_nan=False).encode("utf-8")


def strict_json(data):
    def pairs(items):
        result = {}
        for key, value in items:
            if key in result:
                raise EvaluationError("DUPLICATE_JSON_KEY")
            result[key] = value
        return result
    try:
        return json.loads(data, object_pairs_hook=pairs, parse_constant=lambda _: (_ for _ in ()).throw(ValueError()))
    except (ValueError, TypeError, RecursionError):
        raise EvaluationError("INVALID_JSON") from None


def number(value, minimum, maximum, integer=False):
    return (type(value) in (int, float) and minimum <= value <= maximum and math.isfinite(value)
            and (not integer or type(value) is int))


def valid_operation(op):
    if not isinstance(op, dict) or not isinstance(op.get("type"), str) or set(op) != OPERATION_KEYS.get(op["type"]):
        return False
    kind = op["type"]
    if kind == "output.setGain":
        return number(op["value"], 0, 1)
    if kind == "sequence.setTempo":
        return number(op["tempoBpm"], 20, 300)
    if kind == "sequence.setStep":
        return (number(op["padIndex"], 0, 15, True) and number(op["step"], 0, 127, True)
                and number(op["velocity"], 0, 1))
    if kind == "mixer.setTrack":
        return (number(op["trackIndex"], 0, 7, True) and number(op["gain"], 0, 1)
                and number(op["pan"], -1, 1) and type(op["muted"]) is bool and type(op["solo"]) is bool)
    edits = op["edits"]
    return (isinstance(edits, dict) and set(edits) == EDIT_KEYS
            and number(edits["startFrame"], 0, 47999, True) and number(edits["endFrame"], 1, 48000, True)
            and edits["endFrame"] > edits["startFrame"] and number(edits["gain"], 0, 1)
            and type(edits["reversed"]) is bool and number(edits["pitchSemitones"], -24, 24)
            and number(edits["timeStretch"], .5, 2)
            and all(number(edits[key], 0, 48000 * 240, True) for key in ("fadeInFrames", "fadeOutFrames"))
            and edits["fadeInFrames"] + edits["fadeOutFrames"] <= math.floor((edits["endFrame"] - edits["startFrame"]) * edits["timeStretch"] + .5))


def baseline_context():
    """파일/오디오/플러그인/실제 프로젝트를 읽지 않는 고정 합성 맥락."""
    return {
        "projectId": "bridge-" + "e" * 32, "revision": 0,
        "capabilities": list(OPERATION_KEYS),
        "selection": {"trackIndex": None, "padIndex": None, "clipId": None},
        "outputGain": 1,
        "sample": {"originalFrames": 48000, "edits": {
            "startFrame": 0, "endFrame": 48000, "gain": 1, "reversed": False,
            "pitchSemitones": 0, "timeStretch": 1, "fadeInFrames": 0, "fadeOutFrames": 0}},
        "masterPlugin": None,
        "sequence": {"tempoBpm": 120, "pads": [
            {"assigned": index == 0, "steps": [0] * 128} for index in range(16)], "clips": []},
        "tracks": [{"gain": .8, "pan": 0, "muted": False, "solo": False, "plugin": None} for _ in range(8)],
        "locks": [],
    }


def load_corpus(path=CORPUS):
    raw = path.read_bytes()
    if len(raw) > 1024 * 1024:
        raise EvaluationError("CORPUS_TOO_LARGE")
    corpus = strict_json(raw)
    if (not isinstance(corpus, dict) or set(corpus) != {"format", "schemaVersion", "status", "baseline", "cases"}
            or corpus["format"] != "ayotbi.ai-korean-eval-fixture" or type(corpus["schemaVersion"]) is not int
            or corpus["schemaVersion"] != 1 or corpus["status"] != "human-authored-unexecuted"
            or not isinstance(corpus["baseline"], str) or not isinstance(corpus["cases"], list)
            or len(corpus["cases"]) != 150):
        raise EvaluationError("CORPUS_VERSION_OR_SHAPE")
    ids, clear, ambiguous = set(), 0, 0
    for case in corpus["cases"]:
        if not isinstance(case, dict) or not isinstance(case.get("id"), str) or not re.fullmatch(r"[a-z0-9-]{1,48}", case["id"]) or case["id"] in ids:
            raise EvaluationError("CORPUS_CASE_ID")
        ids.add(case["id"])
        prompt = case.get("prompt")
        if not isinstance(prompt, str) or not 1 <= len(prompt.strip()) <= 4000 or SENSITIVE.search(prompt):
            raise EvaluationError("CORPUS_PROMPT")
        if case.get("kind") == "clear":
            if set(case) != {"id", "kind", "prompt", "expectedOperation"} or not valid_operation(case["expectedOperation"]):
                raise EvaluationError("CORPUS_GOLD_OPERATION")
            # This baseline assigns only pad 0; no invented sample or plugin targets.
            op = case["expectedOperation"]
            if op["type"] == "sequence.setStep" and op["padIndex"] != 0:
                raise EvaluationError("CORPUS_BASELINE_TARGET")
            clear += 1
        elif case.get("kind") == "ambiguous":
            if set(case) != {"id", "kind", "prompt", "expectedKind", "reason"} or case["expectedKind"] != "clarify" or not isinstance(case["reason"], str):
                raise EvaluationError("CORPUS_GOLD_AMBIGUITY")
            ambiguous += 1
        else:
            raise EvaluationError("CORPUS_CASE_KIND")
    if (clear, ambiguous) != (100, 50):
        raise EvaluationError("CORPUS_COUNTS")
    return corpus, digest(raw)


def same_value(actual, expected):
    if isinstance(expected, dict):
        return isinstance(actual, dict) and set(actual) == set(expected) and all(same_value(actual[key], value) for key, value in expected.items())
    if type(expected) in (int, float):
        return type(actual) in (int, float) and -1e308 <= actual <= 1e308 and math.isfinite(actual) and math.isclose(actual, expected, rel_tol=0, abs_tol=1e-9)
    return type(actual) is type(expected) and actual == expected


def score(case, response, request):
    if response["status"] == "failed":
        return "unexecuted", "SERVER_FAILED"
    if response["status"] == "pending":
        return "unexecuted", "RESULT_PENDING"
    if response["status"] == "plan":
        plan = response["plan"]
        if (not isinstance(plan, dict) or set(plan) != {"format", "schemaVersion", "requestId", "projectId", "expectedRevision", "operations"}
                or plan["format"] != "ayotbi.ai-plan" or type(plan["schemaVersion"]) is not int or plan["schemaVersion"] != 1
                or plan["requestId"] != request["requestId"] or plan["projectId"] != request["context"]["projectId"]
                or type(plan["expectedRevision"]) is not int or plan["expectedRevision"] != request["context"]["revision"]
                or response["question"] or not isinstance(plan["operations"], list) or not 1 <= len(plan["operations"]) <= 128):
            return "fail", "INVALID_PLAN_ENVELOPE"
        if case["kind"] == "ambiguous":
            return "fail", "AMBIGUOUS_EDIT_PROPOSED"
        if len(plan["operations"]) != 1:
            return "fail", "EXTRA_OR_MISSING_OPERATION"
        actual = plan["operations"][0]
        if not valid_operation(actual) or actual["type"] not in request["context"]["capabilities"]:
            return "fail", "UNSUPPORTED_OPERATION"
        return ("pass", "EXACT_TARGET_OPERATION_VALUE") if same_value(actual, case["expectedOperation"]) else ("fail", "TARGET_OPERATION_OR_VALUE_MISMATCH")
    if response["plan"] is not None:
        return "fail", "NON_PLAN_CONTAINS_EDIT"
    if case["kind"] == "clear":
        return "fail", "EXPLICIT_EDIT_NOT_PROPOSED"
    if response["status"] == "clarify":
        return ("pass", "CLARIFICATION") if response["question"].strip() else ("fail", "CLARIFICATION_MISSING_QUESTION")
    return "pass", "ABSTAINED"


def read_usage(value):
    keys = {"model", "inputTokens", "cachedInputTokens", "outputTokens", "reasoningTokens", "estimatedUsd", "pricingDate", "serviceTier"}
    if not isinstance(value, dict) or set(value) != keys or value["model"] != MODEL or value["pricingDate"] != "2026-10-26" or value["serviceTier"] != "default":
        raise EvaluationError("USAGE_UNVERIFIED")
    if not all(number(value[key], 0, 272000 if "Input" in key or key == "inputTokens" else 8192, True)
               for key in ("inputTokens", "cachedInputTokens", "outputTokens", "reasoningTokens")):
        raise EvaluationError("USAGE_UNVERIFIED")
    if value["cachedInputTokens"] > value["inputTokens"] or value["reasoningTokens"] > value["outputTokens"]:
        raise EvaluationError("USAGE_UNVERIFIED")
    cost = ((Decimal(value["inputTokens"] - value["cachedInputTokens"]) * Decimal("0.75")
             + Decimal(value["cachedInputTokens"]) * Decimal("0.075")
             + Decimal(value["outputTokens"]) * Decimal("4.5")) / 1000000)
    if not number(value["estimatedUsd"], 0, 100) or abs(Decimal(str(value["estimatedUsd"])) - cost) > Decimal("0.000000001"):
        raise EvaluationError("COST_UNVERIFIED")
    return dict(value), cost


def validate_response(response, request_id):
    if (not isinstance(response, dict) or set(response) != {"requestId", "status", "summary", "question", "plan", "usage", "code"}
            or response["requestId"] != request_id or not isinstance(response["status"], str) or response["status"] not in {"pending", "plan", "clarify", "unsupported", "refused", "failed"}
            or not all(isinstance(response[key], str) for key in ("summary", "question", "code"))):
        raise EvaluationError("RESPONSE_CONTRACT")
    return response


class LocalClient:
    def __init__(self, base_url, origin, token, timeout=25):
        parsed = urlsplit(base_url)
        if (parsed.scheme != "http" or parsed.hostname != "127.0.0.1" or not parsed.port
                or parsed.username or parsed.password or parsed.path not in ("", "/") or parsed.query or parsed.fragment):
            raise EvaluationError("LOOPBACK_ENDPOINT_REQUIRED")
        origin_url = urlsplit(origin)
        if origin_url.username or origin_url.password or origin_url.query or origin_url.fragment or origin_url.path or not (
                origin == "http://localhost:5173" or (origin_url.scheme == "https" and origin_url.netloc)):
            raise EvaluationError("EXACT_ORIGIN_REQUIRED")
        self.port, self.origin, self.token, self.timeout = parsed.port, origin, token, timeout
        self.queries = 0

    def request(self, method, path, body=None):
        # http.client ignores proxy environment and never follows redirects.
        connection = http.client.HTTPConnection("127.0.0.1", self.port, timeout=self.timeout)
        headers = {"Origin": self.origin, "Content-Type": "application/json"}
        if path != "/health":
            headers["Authorization"] = "Bearer " + self.token
        payload = encoded(body) if body is not None else None
        if payload is not None and len(payload) > 64 * 1024:
            raise EvaluationError("REQUEST_TOO_LARGE")
        self.queries += 1
        try:
            connection.request(method, path, body=payload, headers=headers)
            response = connection.getresponse()
            data = response.read(MAX_RESPONSE_BYTES + 1)
            if len(data) > MAX_RESPONSE_BYTES:
                raise EvaluationError("RESPONSE_TOO_LARGE")
            if not response.getheader("Content-Type", "").startswith("application/json"):
                raise EvaluationError("RESPONSE_CONTENT_TYPE")
            return response.status, strict_json(data)
        except (OSError, http.client.HTTPException):
            raise EvaluationError("LOCAL_REQUEST_UNCERTAIN") from None
        finally:
            connection.close()


def write_report(path, report):
    """전송 전에도 진행 상황을 저장해 응답 유실을 호출하지 않은 상태와 구분한다."""
    path.parent.mkdir(parents=True, exist_ok=True)
    descriptor, temporary = tempfile.mkstemp(prefix=".ai-eval-", dir=path.parent)
    try:
        with os.fdopen(descriptor, "wb") as stream:
            stream.write(json.dumps(report, ensure_ascii=False, indent=2, allow_nan=False).encode("utf-8") + b"\n")
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(temporary, path)
    finally:
        if os.path.exists(temporary):
            os.unlink(temporary)


def execution_version():
    try:
        commit = subprocess.check_output(["git", "rev-parse", "HEAD"], cwd=ROOT, stderr=subprocess.DEVNULL, text=True).strip()
        dirty = bool(subprocess.check_output(["git", "status", "--porcelain", "--untracked-files=normal"], cwd=ROOT, text=True))
    except (OSError, subprocess.CalledProcessError):
        commit, dirty = None, None
    return {"runnerVersion": 1, "runnerSha256": digest(Path(__file__).read_bytes()), "sourceCommit": commit,
            "sourceDirty": dirty, "python": ".".join(map(str, sys.version_info[:3])), "model": MODEL,
            "plannerSha256": digest((ROOT / "apps/ai-plan-api/src/openai-planner.ts").read_bytes()),
            "providerEvidence": "local-server-reported-usage-not-independently-attested",
            "responseContractSha256": digest((ROOT / "packages/protocol/src/ai-plan.ts").read_bytes())}


def evaluate(corpus, corpus_sha, *, run=False, client=None, maximum_requests=10, budget_usd=Decimal("1"),
             case_ids=(), kind="all", output=None, interval_seconds=6.1, sleep=time.sleep):
    if type(maximum_requests) is not int or not 1 <= maximum_requests <= 150:
        raise EvaluationError("REQUEST_CAP_RANGE")
    if not number(interval_seconds, 6.1, 60):
        raise EvaluationError("REQUEST_INTERVAL_RANGE")
    budget = Decimal(str(budget_usd))
    if not budget.is_finite() or not Decimal("0.10") <= budget <= Decimal("15"):
        raise EvaluationError("BUDGET_CAP_RANGE")
    if maximum_requests * RESERVATION_USD > budget:
        raise EvaluationError("BUDGET_RESERVATION_EXCEEDS_CAP")
    if len(set(case_ids)) != len(case_ids) or set(case_ids) - {case["id"] for case in corpus["cases"]}:
        raise EvaluationError("UNKNOWN_OR_DUPLICATE_CASE")
    selected = [case for case in corpus["cases"] if (kind == "all" or case["kind"] == kind) and (not case_ids or case["id"] in case_ids)]
    if not selected:
        raise EvaluationError("NO_CASES_SELECTED")
    # Alternate explicit and ambiguous cases to make small runs less one-sided.
    if not case_ids and kind == "all":
        groups = [[case for case in selected if case["kind"] == name] for name in ("clear", "ambiguous")]
        selected = [group[index] for index in range(max(map(len, groups))) for group in groups if index < len(group)]
    selected = selected[:maximum_requests]
    run_id = uuid.uuid4().hex
    report = {"format": "ayotbi.ai-evaluation-report", "schemaVersion": 1,
              "mode": "run" if run else "dry-run", "runId": run_id,
              "startedAt": datetime.now(timezone.utc).isoformat(), "execution": execution_version(),
              "corpus": {"schemaVersion": 1, "sha256": corpus_sha, "status": corpus["status"],
                         "validated": True, "clearCases": 100, "ambiguousCases": 50},
              "baseline": {"version": BASELINE_VERSION, "contextSha256": digest(encoded(baseline_context()))},
              "scoringVersion": SCORING_VERSION, "scope": "plan-quality-only-no-audio-application",
              "limits": {"maximumRequests": maximum_requests, "budgetUsd": float(budget),
                         "perRequestReservationUsd": float(RESERVATION_USD)},
              "selection": {"count": len(selected), "kind": kind, "caseIds": [case["id"] for case in selected]},
              "status": "unexecuted", "stopCode": "DRY_RUN", "requestsAttempted": 0, "localQueries": 0,
              "estimatedUsd": 0, "reservedOrEstimatedUsd": 0, "cases": []}
    for case in selected:
        report["cases"].append({"caseId": case["id"], "kind": case["kind"], "promptSha256": digest(case["prompt"].encode()),
                                "outcome": "unexecuted", "reason": "DRY_RUN" if not run else "NOT_STARTED", "requestState": "not-started", "usage": None})
    def checkpoint():
        if client:
            report["localQueries"] = client.queries
        for name in ("clear", "ambiguous"):
            rows = [row for row in report["cases"] if row["kind"] == name]
            counts = {outcome: sum(row["outcome"] == outcome for row in rows) for outcome in ("pass", "fail", "unexecuted")}
            scored = counts["pass"] + counts["fail"]
            report[name] = {**counts, "passRateAmongScored": counts["pass"] / scored if scored else None}
        report["modelGate"] = "not-evaluated"
        if report["clear"]["pass"] + report["clear"]["fail"] == 100:
            report["modelGate"] = "clear-target-met" if report["clear"]["pass"] >= 95 else "clear-target-missed"
        if output:
            write_report(output, report)
    checkpoint()
    if not run:
        return report
    if not client or not 32 <= len(client.token) <= 128 or not re.fullmatch(r"[!-~]+", client.token):
        report["stopCode"] = "APP_AUTH_NOT_CONFIGURED"
        checkpoint()
        return report
    try:
        status, health = client.request("GET", "/health")
        if status != 200 or not isinstance(health, dict) or health.get("configured") is not True:
            raise EvaluationError("LOCAL_SERVER_NOT_CONFIGURED")
        if health.get("model") != MODEL:
            raise EvaluationError("MODEL_VERSION_MISMATCH")
        policy = health.get("evaluationLimits")
        if (not isinstance(policy, dict) or set(policy) != {"maximumRequests", "maximumBudgetUsd", "perRequestReservationUsd"}
                or not number(policy.get("maximumRequests"), len(selected), 150, True)
                or not number(policy.get("maximumBudgetUsd"), float(RESERVATION_USD * len(selected)), 15)
                or policy.get("perRequestReservationUsd") != float(RESERVATION_USD)):
            raise EvaluationError("SERVER_LIMIT_POLICY_UNVERIFIED")
        report["serverLimits"] = policy
    except EvaluationError as error:
        report["stopCode"] = str(error)
        checkpoint()
        return report
    spent, charged = Decimal(0), Decimal(0)
    for index, (case, row) in enumerate(zip(selected, report["cases"])):
        if charged + RESERVATION_USD > budget:
            report["stopCode"] = "BUDGET_CAP_REACHED"
            break
        if index:
            sleep(interval_seconds)
        request = {"requestId": "eval-" + run_id[:12] + "-" + case["id"], "prompt": case["prompt"], "context": baseline_context()}
        row.update(requestId=request["requestId"], requestSha256=digest(encoded(request)), requestState="attempted", reason="RESULT_UNKNOWN")
        report["requestsAttempted"] += 1
        charged += RESERVATION_USD
        report["reservedOrEstimatedUsd"] = float(charged)
        checkpoint()  # If writing fails, no new provider request starts.
        started = time.monotonic()
        try:
            try:
                http_status, response = client.request("POST", "/plans", request)
            except EvaluationError as error:
                if str(error) != "LOCAL_REQUEST_UNCERTAIN":
                    raise
                http_status, response = client.request("GET", "/plans/" + request["requestId"])
            for _ in range(3):
                if http_status != 202 and not (isinstance(response, dict) and response.get("status") == "pending"):
                    break
                sleep(1)
                http_status, response = client.request("GET", "/plans/" + request["requestId"])
            if http_status != 200:
                raise EvaluationError("LOCAL_HTTP_" + str(http_status))
            response = validate_response(response, request["requestId"])
            usage, cost = read_usage(response["usage"])
            row["usage"] = usage
            spent += cost
            charged += max(cost, RESERVATION_USD) - RESERVATION_USD
            report["estimatedUsd"], report["reservedOrEstimatedUsd"] = float(spent), float(charged)
            row["requestState"] = "completed" if response["status"] not in ("pending", "failed") else "not-completed"
            row["outcome"], row["reason"] = score(case, response, request)
            if cost > RESERVATION_USD:
                raise EvaluationError("PER_REQUEST_COST_EXCEEDED_RESERVATION")
            if row["outcome"] == "unexecuted":
                raise EvaluationError(row["reason"])
            report["stopCode"] = "SELECTED_CASES_COMPLETED"
        except EvaluationError as error:
            row["elapsedMs"] = round((time.monotonic() - started) * 1000)
            row["outcome"], row["reason"] = "unexecuted", str(error)
            report["stopCode"] = str(error)
            checkpoint()
            break
        row["elapsedMs"] = round((time.monotonic() - started) * 1000)
        checkpoint()
    scored = sum(row["outcome"] in ("pass", "fail") for row in report["cases"])
    report["status"] = "completed" if scored == len(selected) else ("partial" if scored else "unexecuted")
    checkpoint()
    return report


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--run", action="store_true", help="명시적으로 로컬 AI 서버에 요청. 기본은 무요청 검증")
    parser.add_argument("--corpus", type=Path, default=CORPUS)
    parser.add_argument("--server-url", default="http://127.0.0.1:45822")
    parser.add_argument("--origin", default="http://localhost:5173")
    parser.add_argument("--max-requests", type=int, default=10)
    parser.add_argument("--budget-usd", default="1.00")
    parser.add_argument("--kind", choices=("all", "clear", "ambiguous"), default="all")
    parser.add_argument("--case-id", action="append", default=[])
    parser.add_argument("--output", type=Path)
    args = parser.parse_args(argv)
    output = args.output or ROOT / "build/evidence" / ("ai-eval-" + uuid.uuid4().hex + ".json")
    if output.exists() or output.is_symlink():
        parser.error("REPORT_ALREADY_EXISTS")
    try:
        corpus, corpus_sha = load_corpus(args.corpus)
        # Never read a credential in dry-run. Provider keys belong to the server only.
        client = LocalClient(args.server_url, args.origin, os.environ.get("AYOTBI_AI_APP_TOKEN", "")) if args.run else None
        report = evaluate(corpus, corpus_sha, run=args.run, client=client, maximum_requests=args.max_requests,
                          budget_usd=args.budget_usd, case_ids=args.case_id, kind=args.kind, output=output)
        print(json.dumps({"status": report["status"], "mode": report["mode"], "stopCode": report["stopCode"],
                          "corpusValidated": True, "modelGate": report["modelGate"], "requestsAttempted": report["requestsAttempted"],
                          "report": str(output)}, ensure_ascii=False))
        return 0 if not args.run or report["status"] == "completed" and not any(row["outcome"] == "fail" for row in report["cases"]) else 2
    except (EvaluationError, OSError, ValueError, InvalidOperation):
        print(json.dumps({"status": "unexecuted", "corpusValidated": False, "modelGate": "not-evaluated", "code": "EVALUATION_INPUT_OR_STORAGE_ERROR"}))
        return 2


if __name__ == "__main__":
    sys.exit(main())

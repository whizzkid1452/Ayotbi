"""실제 공급자를 호출하지 않고 loopback mock HTTP로 평가 실행 경계를 검사한다."""
import copy
import importlib.util
import json
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
import tempfile
import threading
import unittest

ROOT = Path(__file__).resolve().parents[1]
spec = importlib.util.spec_from_file_location("ai_evaluation", ROOT / "scripts/evaluate-ai-plans.py")
evaluation = importlib.util.module_from_spec(spec)
spec.loader.exec_module(evaluation)
TOKEN = "mock-evaluation-token-" + "x" * 32


def usage():
    return {"model": evaluation.MODEL, "inputTokens": 100, "cachedInputTokens": 0,
            "outputTokens": 20, "reasoningTokens": 0, "estimatedUsd": .000165,
            "pricingDate": "2026-10-26", "serviceTier": "default"}


def response_for(request, case):
    return {"requestId": request["requestId"], "status": "plan" if case["kind"] == "clear" else "clarify",
            "summary": "mock raw summary must not be logged", "question": "어느 대상을 바꿀까요?" if case["kind"] == "ambiguous" else "",
            "plan": {"format": "ayotbi.ai-plan", "schemaVersion": 1, "requestId": request["requestId"],
                     "projectId": request["context"]["projectId"], "expectedRevision": 0,
                     "operations": [case["expectedOperation"]]} if case["kind"] == "clear" else None,
            "usage": usage(), "code": ""}


class MockServer:
    def __init__(self, cases, mode="normal"):
        self.cases, self.mode, self.requests, self.records = cases, mode, [], {}
        owner = self
        class Handler(BaseHTTPRequestHandler):
            def log_message(self, *_):
                pass
            def send(self, status, data):
                self.send_response(status)
                self.send_header("Content-Type", "application/json")
                self.end_headers()
                self.wfile.write(json.dumps(data).encode())
            def do_GET(self):
                owner.requests.append(("GET", self.path))
                if self.headers.get("Origin") != "http://localhost:5173":
                    self.send(403, {})
                elif self.path == "/health":
                    self.send(200, {"configured": owner.mode != "unconfigured", "model": evaluation.MODEL,
                                     "evaluationLimits": {"maximumRequests": 150, "maximumBudgetUsd": 15, "perRequestReservationUsd": .1, **({"unexpected": TOKEN} if owner.mode == "policy-extra" else {})}})
                else:
                    if self.headers.get("Authorization") != "Bearer " + TOKEN:
                        self.send(401, {})
                        return
                    record = owner.records.get(self.path.removeprefix("/plans/"))
                    self.send(200 if record else 404, record or {"code": "PLAN_UNKNOWN"})
            def do_POST(self):
                owner.requests.append(("POST", self.path))
                if self.headers.get("Authorization") != "Bearer " + TOKEN or self.headers.get("Origin") != "http://localhost:5173":
                    self.send(403, {})
                    return
                request = json.loads(self.rfile.read(int(self.headers["Content-Length"])))
                case = next(case for case in owner.cases if request["requestId"].endswith(case["id"]))
                response = response_for(request, case)
                if owner.mode == "unknown-cost":
                    response["usage"]["estimatedUsd"] = None
                if owner.mode == "failed":
                    response.update(status="failed", plan=None, code="SECRET_RAW_PROVIDER_FAILURE")
                if owner.mode == "wrong-value":
                    response["plan"]["operations"][0] = {"type": "output.setGain", "value": .99}
                owner.records[request["requestId"]] = response
                if owner.mode == "lost-response":
                    self.connection.shutdown(2)
                    self.connection.close()
                else:
                    self.send(200, response)
        self.server = ThreadingHTTPServer(("127.0.0.1", 0), Handler)
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
    def __enter__(self):
        self.thread.start()
        return self
    def client(self):
        return evaluation.LocalClient("http://127.0.0.1:" + str(self.server.server_port), "http://localhost:5173", TOKEN)
    def __exit__(self, *_):
        self.server.shutdown()
        self.server.server_close()
        self.thread.join()


class EvaluationTests(unittest.TestCase):
    def setUp(self):
        self.corpus, self.sha = evaluation.load_corpus()
        self.clear = self.corpus["cases"][0]
        self.ambiguous = self.corpus["cases"][100]
        self.request = {"requestId": "eval-unit-test", "context": evaluation.baseline_context(), "prompt": self.clear["prompt"]}
    def run_mock(self, mode="normal", cap=2):
        with tempfile.TemporaryDirectory() as directory, MockServer(self.corpus["cases"], mode) as server:
            path = Path(directory) / "report.json"
            report = evaluation.evaluate(self.corpus, self.sha, run=True, client=server.client(), maximum_requests=cap,
                                         output=path, sleep=lambda _: None)
            self.assertEqual(json.loads(path.read_text()), report)
            self.assertEqual(path.stat().st_mode & 0o777, 0o600)
            serialized = path.read_text()
            for excluded in (TOKEN, self.clear["prompt"], "mock raw summary", "SECRET_RAW_PROVIDER_FAILURE", "어느 대상을"):
                self.assertNotIn(excluded, serialized)
            return report, list(server.requests)
    def test_dry_run_never_connects_or_claims_a_model_pass(self):
        class NeverClient:
            queries = 0
            def request(self, *_):
                raise AssertionError("dry-run cannot call HTTP")
        report = evaluation.evaluate(self.corpus, self.sha, client=NeverClient())
        self.assertTrue(report["corpus"]["validated"])
        self.assertEqual(report["requestsAttempted"], 0)
        self.assertEqual(report["clear"]["pass"], 0)
        self.assertIsNone(report["clear"]["passRateAmongScored"])
        self.assertEqual(report["modelGate"], "not-evaluated")
        self.assertEqual(report["status"], "unexecuted")
    def test_corpus_version_duplicate_gold_and_sensitive_prompt_are_rejected(self):
        mutations = [lambda value: value.update(schemaVersion=2),
                     lambda value: value["cases"][1].update(id=value["cases"][0]["id"]),
                     lambda value: value["cases"][0]["expectedOperation"].update(type="history.undo"),
                     lambda value: value["cases"][0].update(prompt="use sk-private-credential"),
                     lambda value: value["cases"][0]["expectedOperation"].update(type=[])]
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "corpus.json"
            for mutation in mutations:
                document = copy.deepcopy(self.corpus)
                mutation(document)
                path.write_text(json.dumps(document))
                with self.assertRaises(evaluation.EvaluationError):
                    evaluation.load_corpus(path)
        with self.assertRaises(evaluation.EvaluationError):
            evaluation.strict_json('{"id":1,"id":2}')
    def test_exact_operation_requires_target_value_and_no_extra_effect(self):
        response = response_for(self.request, self.clear)
        self.assertEqual(evaluation.score(self.clear, response, self.request)[0], "pass")
        response["plan"]["operations"][0] = {"type": "output.setGain", "value": True}
        self.assertEqual(evaluation.score(self.clear, response, self.request)[0], "fail")
        response["plan"]["operations"] = [self.clear["expectedOperation"], {"type": "sequence.setTempo", "tempoBpm": 120}]
        self.assertEqual(evaluation.score(self.clear, response, self.request)[1], "EXTRA_OR_MISSING_OPERATION")
        case = self.corpus["cases"][40]
        response = response_for(self.request, case)
        response["plan"]["operations"] = [dict(case["expectedOperation"], padIndex=1)]
        self.assertEqual(evaluation.score(case, response, self.request)[0], "fail")
    def test_ambiguity_requires_question_or_abstention_without_edits(self):
        response = response_for(self.request, self.ambiguous)
        self.assertEqual(evaluation.score(self.ambiguous, response, self.request), ("pass", "CLARIFICATION"))
        response["question"] = ""
        self.assertEqual(evaluation.score(self.ambiguous, response, self.request)[0], "fail")
        response["status"] = "unsupported"
        self.assertEqual(evaluation.score(self.ambiguous, response, self.request), ("pass", "ABSTAINED"))
        self.assertEqual(evaluation.score(self.ambiguous, response_for(self.request, self.clear), self.request)[0], "fail")
    def test_mock_http_records_tokens_cost_versions_and_request_caps(self):
        report, requests = self.run_mock()
        self.assertEqual(report["status"], "completed")
        self.assertEqual(report["clear"]["pass"], 1)
        self.assertEqual(report["ambiguous"]["pass"], 1)
        self.assertEqual(report["requestsAttempted"], 2)
        self.assertEqual(report["estimatedUsd"], .00033)
        self.assertEqual(report["reservedOrEstimatedUsd"], .2)
        self.assertEqual(report["cases"][0]["usage"]["inputTokens"], 100)
        self.assertEqual(report["execution"]["model"], evaluation.MODEL)
        self.assertEqual(sum(method == "POST" for method, _ in requests), 2)
        self.assertEqual(report["modelGate"], "not-evaluated")
    def test_not_configured_sends_no_plan_request(self):
        report, requests = self.run_mock("unconfigured")
        self.assertEqual(report["stopCode"], "LOCAL_SERVER_NOT_CONFIGURED")
        self.assertEqual(report["status"], "unexecuted")
        self.assertEqual(requests, [("GET", "/health")])
        self.assertEqual(report["requestsAttempted"], 0)
    def test_missing_auth_and_budget_fail_before_http(self):
        client = evaluation.LocalClient("http://127.0.0.1:1", "http://localhost:5173", "")
        report = evaluation.evaluate(self.corpus, self.sha, run=True, client=client)
        self.assertEqual(report["stopCode"], "APP_AUTH_NOT_CONFIGURED")
        self.assertEqual(client.queries, 0)
        for cap, budget in ((151, 15), (2, ".1"), (0, 1), (1, "NaN")):
            with self.assertRaises(evaluation.EvaluationError):
                evaluation.evaluate(self.corpus, self.sha, run=True, client=client, maximum_requests=cap, budget_usd=budget)
    def test_uncertain_response_gets_same_id_and_never_reposts(self):
        report, requests = self.run_mock("lost-response")
        self.assertEqual(report["status"], "completed")
        self.assertEqual(sum(method == "POST" for method, _ in requests), 2)
        self.assertEqual(sum(path.startswith("/plans/eval-") for method, path in requests if method == "GET"), 2)
    def test_unknown_cost_or_provider_failure_stops_and_is_not_model_failure(self):
        for mode, code in (("unknown-cost", "COST_UNVERIFIED"), ("failed", "SERVER_FAILED")):
            report, requests = self.run_mock(mode)
            self.assertEqual(report["stopCode"], code)
            self.assertEqual(report["status"], "unexecuted")
            self.assertEqual(report["clear"]["fail"], 0)
            self.assertEqual(sum(method == "POST" for method, _ in requests), 1)
            self.assertEqual(report["reservedOrEstimatedUsd"], .1)
    def test_health_policy_with_extra_fields_is_not_saved_or_used(self):
        report, requests = self.run_mock("policy-extra")
        self.assertEqual(report["stopCode"], "SERVER_LIMIT_POLICY_UNVERIFIED")
        self.assertNotIn("serverLimits", report)
        self.assertEqual(requests, [("GET", "/health")])
    def test_pending_or_mismatched_response_is_not_scored(self):
        response = response_for(self.request, self.clear)
        response["requestId"] = "different-request"
        with self.assertRaises(evaluation.EvaluationError):
            evaluation.validate_response(response, self.request["requestId"])
        response["status"] = "pending"
        self.assertEqual(evaluation.score(self.clear, response, self.request), ("unexecuted", "RESULT_PENDING"))
    def test_model_wrong_value_is_scored_failure(self):
        report, _ = self.run_mock("wrong-value", cap=1)
        self.assertEqual(report["status"], "completed")
        self.assertEqual(report["clear"]["fail"], 1)
        self.assertEqual(report["cases"][0]["reason"], "TARGET_OPERATION_OR_VALUE_MISMATCH")
    def test_no_redirect_proxy_remote_or_embedded_credentials(self):
        for url in ("https://127.0.0.1:45822", "http://localhost:45822", "http://example.com:45822", "http://secret@127.0.0.1:45822", "http://127.0.0.1:45822/plans"):
            with self.assertRaises(evaluation.EvaluationError):
                evaluation.LocalClient(url, "http://localhost:5173", TOKEN)
        with self.assertRaises(evaluation.EvaluationError):
            evaluation.LocalClient("http://127.0.0.1:45822", "https://example.com/path", TOKEN)
    def test_storage_failure_prevents_post(self):
        with tempfile.TemporaryDirectory() as directory, MockServer(self.corpus["cases"]) as server:
            with self.assertRaises(OSError):
                evaluation.evaluate(self.corpus, self.sha, run=True, client=server.client(), output=Path(directory))
            self.assertEqual(server.requests, [])


if __name__ == "__main__":
    unittest.main()

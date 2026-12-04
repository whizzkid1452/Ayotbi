package collaboration

import (
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"net/url"
	"strings"
	"sync/atomic"
	"testing"

	"golang.org/x/oauth2"
)

func TestHostedAssistantSessionAndLimits(t *testing.T) {
	pool := integrationPool(t)
	const summary = `{"totalChanges":2,"groups":[{"kind":"track","action":"modified","property":"gainDb","count":2}]}`
	const commitDraft = "트랙 게인을 조정"
	var upstreamRequests atomic.Int32
	qwen := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		upstreamRequests.Add(1)
		var request struct {
			Model    string
			Messages []struct{ Role, Content string }
		}
		if r.Method != http.MethodPost || r.URL.Path != "/v1/chat/completions" ||
			r.Header.Get("Authorization") != "Bearer provider-test-key" ||
			json.NewDecoder(r.Body).Decode(&request) != nil || request.Model != defaultQwenModel ||
			len(request.Messages) != 2 || request.Messages[0].Role != "system" || request.Messages[1].Role != "user" {
			t.Error("unexpected provider request")
			w.WriteHeader(http.StatusBadRequest)
			return
		}

		var content string
		switch request.Messages[0].Content {
		case assistantPrompt:
			if request.Messages[1].Content != "보컬을 3dB 내려줘" {
				t.Error("unexpected editor request")
			}
			content = `{"kind":"operations","message":"","operations":[{"action":"adjust_gain","target":"track","reference":"named","name":"보컬","value":-3}]}`
		case commitMessagePrompt:
			rows, instruction, found := strings.Cut(request.Messages[1].Content, "\n\n")
			if !found || rows != "전체 변경 2건.\n- 객체: track, 동작: 변경, 속성: gainDb, 개수: 2" ||
				!strings.Contains(instruction, `"message"`) {
				t.Error("unexpected commit summary")
			}
			content = `{"message":"` + commitDraft + `"}`
		default:
			t.Error("unknown assistant prompt")
			w.WriteHeader(http.StatusBadRequest)
			return
		}
		writeJSON(w, http.StatusOK, map[string]any{"choices": []any{map[string]any{
			"message": map[string]string{"content": content},
		}}})
	}))
	t.Cleanup(qwen.Close)

	oidc, setIdentity := testProvider(t)
	listener := httptest.NewUnstartedServer(nil)
	t.Cleanup(listener.Close)
	origin := "http://" + listener.Listener.Addr().String()
	handler, err := NewServer(t.Context(), pool, Config{
		Origin: origin, Issuer: oidc.URL, ClientID: "test-client", ClientSecret: "test-secret", AllowLoopbackHTTP: true,
		Assistant: AssistantConfig{QwenAPIKey: "provider-test-key", QwenBaseURL: qwen.URL + "/v1",
			DailyLimit: 2, AccountDailyLimit: 1, OpenSignup: true},
	})
	if err != nil {
		t.Fatal(err)
	}
	listener.Config.Handler = handler
	listener.Start()

	account := func(email string) string {
		t.Helper()
		setIdentity(testIdentity{email, email, true})
		browser := newBrowser(t)
		callback := loginThroughProvider(t, browser, origin+"/v1/auth/login")
		response(t, browser, "GET", callback, "", "", nil, 403, nil)

		redirect, verifier, state := "http://127.0.0.1:53092"+nativeCallback, randomToken(), randomToken()
		query := url.Values{"redirect_uri": {redirect}, "state": {state},
			"code_challenge": {oauth2.S256ChallengeFromVerifier(verifier)}, "code_challenge_method": {"S256"}}
		callback = loginThroughProvider(t, browser, origin+"/v1/native/authorize?"+query.Encode())
		target := response(t, browser, "GET", callback, "", "", nil, 303, nil)
		result, err := url.Parse(target)
		if err != nil || !strings.HasPrefix(target, redirect+"?") || result.Query().Get("state") != state {
			t.Fatal("native signup did not return to the desktop redirect")
		}

		var token struct {
			AccessToken string `json:"access_token"`
		}
		response(t, browser, "POST", origin+"/v1/native/token", "", "", map[string]string{
			"code": result.Query().Get("code"), "redirect_uri": redirect, "code_verifier": verifier,
		}, 200, &token)
		var projects []project
		response(t, browser, "GET", origin+"/v1/projects", token.AccessToken, "", nil, 200, &projects)
		if len(projects) != 0 {
			t.Fatal("native signup granted access to a collaboration project")
		}
		return token.AccessToken
	}

	first, second, third := account("first@example.test"), account("second@example.test"), account("third@example.test")
	client := listener.Client()
	endpoint := origin + "/v1/assistant/interpret"
	commitEndpoint := origin + "/v1/assistant/commit-message"
	commitPayload := json.RawMessage(summary)
	payload := map[string]string{"text": "보컬을 3dB 내려줘"}
	response(t, client, "POST", endpoint, "", "", payload, 401, nil)
	response(t, client, "POST", commitEndpoint, "", "", commitPayload, 401, nil)
	response(t, client, "POST", commitEndpoint, first, "", commitChanges{}, 400, nil)
	response(t, client, "POST", endpoint, first, "", map[string]string{"text": strings.Repeat("가", 1001)}, 400, nil)
	var result struct{ Intent json.RawMessage }
	response(t, client, "POST", endpoint, first, "", payload, 200, &result)
	if !strings.Contains(string(result.Intent), "\"value\":-3") {
		t.Fatal("intent missing expected gain change")
	}

	response(t, client, "POST", commitEndpoint, first, "", commitPayload, 429, nil)
	var draft commitMessage
	response(t, client, "POST", commitEndpoint, second, "", commitPayload, 200, &draft)
	if draft.Message != commitDraft {
		t.Fatalf("unexpected commit message %q", draft.Message)
	}
	response(t, client, "POST", endpoint, third, "", payload, 429, nil)
	if total := upstreamRequests.Load(); total != 2 {
		t.Fatalf("upstream received %d requests; want 2", total)
	}

	if _, err := pool.Exec(t.Context(), "UPDATE assistant_daily_requests SET day = day - 1"); err != nil {
		t.Fatal(err)
	}
	response(t, client, "POST", endpoint, first, "", payload, 200, nil)
}

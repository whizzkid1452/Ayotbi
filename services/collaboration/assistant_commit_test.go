package collaboration

import (
	"encoding/json"
	"strings"
	"testing"
)

func TestParseCommitMessage(t *testing.T) {
	for _, bad := range []string{
		`{}`, `{"message":null}`, `{"message":3}`, `{"message":"   "}`,
		`{"message":"첫 줄\n다음 줄"}`, `{"message":"제목\u0000본문"}`,
		`{"message":"` + strings.Repeat("가", 73) + `"}`,
	} {
		if _, err := parseCommitMessage(json.RawMessage(bad)); err == nil {
			t.Errorf("expected to reject %s", bad)
		}
	}

	result, err := parseCommitMessage(json.RawMessage(`{"message":"  킥 클립을 추가 "}`))
	if err != nil || result.Message != "킥 클립을 추가" {
		t.Fatalf("unexpected commit message %#v: %v", result, err)
	}
}

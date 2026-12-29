package restored

import (
	"context"
	"database/sql"
	"fmt"
	"net/http"
	"net/http/httptest"
	"net/netip"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/homeworldz/server/grid/internal/identifier"
	_ "github.com/jackc/pgx/v5/stdlib"
)

func TestCleanName(t *testing.T) {
	for given, want := range map[string]string{
		"Curt Halberd":              "Curt Halberd",
		"Curt.Halberd @grid.org:80": "Curt Halberd",
		"  Curt   Halberd ":         "Curt Halberd",
		"Curt Halberd (InWorldz)":   "Curt Halberd InWorldz",
		"Curt\x00 Hal\u202eberd":    "Curt Halberd",
		" . ":                       "",
		"":                          "",
	} {
		if got := CleanName(given); got != want {
			t.Errorf("CleanName(%q) = %q, want %q", given, got, want)
		}
	}
}

func TestNameKeyTakesLookalikesForOne(t *testing.T) {
	want := NameKey("julia.hathor")
	for _, name := range []string{"Julia Hathor", "JuIia Hathor", "Ju1ia Hath0r", "Julia-Hathor"} {
		if NameKey(name) != want {
			t.Errorf("%q is not taken for julia.hathor", name)
		}
	}
	if NameKey("Julia Hather") == want {
		t.Error("another name is taken for julia.hathor")
	}
}

func TestHomeOf(t *testing.T) {
	for data, want := range map[string]string{
		"http://Grid.org:8002/;A B":     "http://grid.org:8002/",
		"grid.org:8002;A B":             "http://grid.org:8002/",
		"https://grid.org/path?x=1;A B": "https://grid.org/",
		"file:///etc/passwd;A B":        "",
		"http://u:p@grid.org;A B":       "",
		";A B":                          "",
	} {
		if got, name := HomeOf(data); got != want || name != "A B" {
			t.Errorf("HomeOf(%q) = %q, %q", data, got, name)
		}
	}
}

func TestOnlyPublicAddressesAreContacted(t *testing.T) {
	for _, address := range []string{"127.0.0.1", "10.0.0.1", "192.168.1.1", "169.254.169.254",
		"100.64.0.1", "::1", "::ffff:127.0.0.1", "fd00::1", "0.0.0.0"} {
		if public(netip.MustParseAddr(address)) {
			t.Errorf("%s would be contacted", address)
		}
	}
	if !public(netip.MustParseAddr("8.8.8.8")) {
		t.Error("a public address would not be contacted")
	}
	reached := false
	server := httptest.NewServer(http.HandlerFunc(func(http.ResponseWriter, *http.Request) { reached = true }))
	defer server.Close()
	if _, err := NewHomeGrids().Name(context.Background(), server.URL+"/", "x"); err == nil || reached {
		t.Fatalf("this machine was contacted: %v", err)
	}
}

func TestHomeGridAnswers(t *testing.T) {
	answer := ""
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		fmt.Fprint(w, `<?xml version="1.0"?><methodResponse><params><param><value><struct>`+answer+
			`</struct></value></param></params></methodResponse>`)
	}))
	defer server.Close()
	grids := &HomeGrids{client: server.Client()}
	answer = `<member><name>user_firstname</name><value><string>Curt</string></value></member>` +
		`<member><name>user_lastname</name><value>Halberd</value></member>` +
		`<member><name>result</name><value><string>success</string></value></member>`
	if name, err := grids.Name(context.Background(), server.URL, "x"); err != nil || name != "Curt Halberd" {
		t.Fatalf("name = %q, %v", name, err)
	}
	answer = `<member><name>result</name><value><string>failure</string></value></member>`
	if _, err := grids.Name(context.Background(), server.URL, "x"); err != ErrUnknownThere {
		t.Fatalf("unknown user = %v", err)
	}
}

type fakeGrids map[string]string

func (f fakeGrids) Name(_ context.Context, _, id string) (string, error) {
	if name := f[id]; name != "" {
		return name, nil
	}
	return "", ErrUnknownThere
}

func TestPostgresAdmit(t *testing.T) {
	databaseURL := os.Getenv("HOMEWORLDZ_TEST_DATABASE_URL")
	if databaseURL == "" {
		t.Skip("HOMEWORLDZ_TEST_DATABASE_URL is not configured")
	}
	db, err := sql.Open("pgx", databaseURL)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { _ = db.Close() })
	ctx, cancel := context.WithTimeout(context.Background(), 20*time.Second)
	defer cancel()
	// Letters only, so that the names of one run are not taken for another's.
	unique := strings.Map(func(r rune) rune { return 'a' + (r - '0') }, fmt.Sprint(time.Now().UnixNano()))
	id := func() string {
		t.Helper()
		value, err := identifier.NewUUID()
		if err != nil {
			t.Fatal(err)
		}
		t.Cleanup(func() {
			_, _ = db.Exec("DELETE FROM users WHERE id = $1", value)
			_, _ = db.Exec("DELETE FROM former_residents WHERE id = $1", value)
		})
		return value
	}
	account, resident, plain, abroad, nameless, thief, twin := id(), id(), id(), id(), id(), id(), id()
	if _, err := db.ExecContext(ctx, "INSERT INTO users (id, username) VALUES ($1, $2)",
		account, "real."+unique); err != nil {
		t.Fatal(err)
	}
	store := NewStore(db, fakeGrids{abroad: "Abroad " + unique})
	if _, err := store.LoadResidents(ctx, "InWorldz", []Resident{{resident, "Julia " + unique}}); err != nil {
		t.Fatal(err)
	}
	admit := func(creators ...Creator) []Outcome {
		t.Helper()
		outcomes, err := store.Admit(ctx, "test.oar", LabelRestored, creators)
		if err != nil {
			t.Fatal(err)
		}
		return outcomes
	}
	got := admit(
		Creator{ID: account, Name: "Somebody Else"},
		Creator{ID: resident, Name: "Not Julia"},
		Creator{ID: plain, Name: "Plain " + unique},
		Creator{ID: abroad, Data: "http://grid.example/;Old Name"},
		Creator{ID: nameless},
		Creator{ID: thief, Name: "JuIia " + strings.ToUpper(unique)},
		Creator{ID: twin, Name: "Real " + unique},
	)
	for index, want := range []string{"real." + unique, "Julia." + unique + " (InWorldz)",
		"Plain." + unique + " (Restored)", "Abroad." + unique + " (HG)"} {
		if got[index].Username != want {
			t.Errorf("creator %d is %q, want %q", index, got[index].Username, want)
		}
	}
	if !got[0].Account || got[0].New {
		t.Error("the account here was not taken for one")
	}
	for _, index := range []int{4, 5, 6} {
		if !strings.HasPrefix(got[index].Username, "User") ||
			!strings.HasSuffix(got[index].Username, ".Unknown (Restored)") {
			t.Errorf("creator %d is %q, want an unknown", index, got[index].Username)
		}
	}
	if got[4].Held != "" || got[5].Held == "" || got[6].Held == "" {
		t.Errorf("held: %q, %q, %q", got[4].Held, got[5].Held, got[6].Held)
	}

	// Again: nobody is new, nobody is renamed, and what was held stays held.
	again := admit(Creator{ID: plain, Name: "Other " + unique}, Creator{ID: thief, Name: "JuIia " + unique})
	if again[0].New || again[0].Username != got[2].Username || again[1].Username != got[5].Username ||
		again[1].Held == "" {
		t.Errorf("admitted again: %+v", again)
	}
	// A name learnt later is used.
	named := admit(Creator{ID: nameless, Name: "Learnt " + unique})
	if named[0].Username != "Learnt."+unique+" (Restored)" {
		t.Errorf("learnt name = %q", named[0].Username)
	}
	if name, err := store.Approve(ctx, thief, ""); err != nil || !strings.HasPrefix(name, "JuIia.") {
		t.Errorf("approved = %q, %v", name, err)
	}
	if _, err := store.Approve(ctx, account, "Any Body"); err == nil {
		t.Error("somebody's own account was renamed")
	}
	if _, err := db.ExecContext(ctx, "UPDATE users SET password_hash = 'x' WHERE id = $1", plain); err == nil {
		t.Error("a restored account was given a password")
	}
}

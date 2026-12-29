// restored-creators gives the people whose work a region archive holds an
// account to be named by, on the grid host. docs/ARCHIVES.md is the guide.
package main

import (
	"bufio"
	"context"
	"database/sql"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"os"
	"os/signal"
	"path/filepath"
	"regexp"
	"strings"

	"github.com/homeworldz/server/grid/internal/config"
	"github.com/homeworldz/server/grid/internal/restored"
	"github.com/homeworldz/server/grid/internal/schema"
	"github.com/homeworldz/server/grid/internal/webaccount"
	_ "github.com/jackc/pgx/v5/stdlib"
)

const usage = `Names the creators of what a region archive holds.

  restored-creators [-config <dir>] admit [-from <label>] <creators.json> <admitted.txt>
      give each creator an account, and write the ids for homeworldz-oar --creators
  restored-creators [-config <dir>] approve <uuid> [<name>]
      show a name that was held back, or set another
  restored-creators [-config <dir>] residents <grid> <list.txt>
      record the people of a grid that has closed, one "uuid name" to a line
  restored-creators [-config <dir>] emails <list.txt>
      record the addresses that grid had for them, one "uuid address" to a line
  restored-creators [-config <dir>] held
      list registrations waiting under the name of one of those people
  restored-creators [-config <dir>] decide <userid> same|new|refuse
      it is them, and the account gets the id they had; it is somebody else, who
      may have the name; or neither, and the registration is removed

  -from <label>    what to put after the name of somebody whose grid nothing
                   tells, in place of (Restored)
`

var uuidPattern = regexp.MustCompile(`^[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}$`)

func main() {
	configDirectory := flag.String("config", "config", "directory containing grid.ini and db.ini")
	flag.Usage = func() { fmt.Fprint(os.Stderr, usage) }
	flag.Parse()
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt)
	defer stop()
	if err := run(ctx, *configDirectory, flag.Args()); err != nil {
		fmt.Fprintln(os.Stderr, "restored-creators:", err)
		os.Exit(1)
	}
}

func run(ctx context.Context, configDirectory string, arguments []string) error {
	if len(arguments) == 0 {
		return errors.New("say what to do; see -h")
	}
	settings, err := config.LoadGrid(filepath.Clean(configDirectory))
	if err != nil {
		return err
	}
	if settings.DatabaseURL == "" {
		return errors.New("database URL is not configured")
	}
	database, err := sql.Open("pgx", settings.DatabaseURL)
	if err != nil {
		return fmt.Errorf("open database: %w", err)
	}
	defer database.Close()
	if err := schema.Verify(ctx, database, nil); err != nil {
		return err
	}
	store := restored.NewStore(database, restored.NewHomeGrids())
	switch command, rest := arguments[0], arguments[1:]; command {
	case "admit":
		return admit(ctx, store, rest)
	case "approve":
		if len(rest) == 0 || !uuidPattern.MatchString(strings.ToLower(rest[0])) {
			return errors.New("approve takes a creator's UUID")
		}
		name, err := store.Approve(ctx, strings.ToLower(rest[0]), strings.Join(rest[1:], " "))
		if err != nil {
			return err
		}
		fmt.Printf("They are now %s. A region already running shows it after its next restart.\n", restored.Shown(name))
		return nil
	case "residents":
		if len(rest) != 2 {
			return errors.New("residents takes the grid's name and a list")
		}
		residents, err := readResidents(rest[1])
		if err != nil {
			return err
		}
		count, err := store.LoadResidents(ctx, rest[0], residents)
		if err != nil {
			return err
		}
		fmt.Printf("%d residents of %s recorded.\n", count, rest[0])
		return nil
	case "emails":
		if len(rest) != 1 {
			return errors.New("emails takes a list")
		}
		residents, err := readResidents(rest[0])
		if err != nil {
			return err
		}
		count, err := store.LoadEmails(ctx, residents)
		if err != nil {
			return err
		}
		fmt.Printf("%d addresses recorded, %d left out for want of a resident or a usable address.\n",
			count, len(residents)-count)
		return nil
	case "held":
		list, err := webaccount.NewPostgresStore(database).Held(ctx)
		if err != nil {
			return err
		}
		for _, held := range list {
			asked := "no old address to ask"
			if held.HasEmail {
				asked = "asked at the old address"
			}
			fmt.Printf("%s  since %s: %s of %s (%s), %s\n", held.Userid,
				held.Since.Format("2006-01-02"), held.Resident, held.Grid, held.ResidentID, asked)
		}
		fmt.Printf("%d registrations held.\n", len(list))
		return nil
	case "decide":
		if len(rest) != 2 {
			return errors.New("decide takes a userid, as held lists it, and same, new or refuse")
		}
		if err := webaccount.NewPostgresStore(database).DecideHeld(ctx, rest[0], rest[1]); err != nil {
			return err
		}
		if rest[1] != webaccount.DecideRefuse {
			fmt.Println("Done. Their emailed link works now; if it has expired, a new one can be sent from the site.")
		} else {
			fmt.Println("Removed.")
		}
		return nil
	default:
		return fmt.Errorf("what is %q? See -h", command)
	}
}

func readResidents(path string) ([]restored.Resident, error) {
	file, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer file.Close()
	var residents []restored.Resident
	lines := bufio.NewScanner(file)
	for number := 1; lines.Scan(); number++ {
		line := strings.TrimSpace(lines.Text())
		if line == "" {
			continue
		}
		fields := strings.Fields(line)
		id := strings.ToLower(fields[0])
		if !uuidPattern.MatchString(id) || len(fields) < 2 {
			return nil, fmt.Errorf("%s line %d is not \"uuid name\"", path, number)
		}
		residents = append(residents, restored.Resident{ID: id, Name: strings.Join(fields[1:], " ")})
	}
	return residents, lines.Err()
}

func admit(ctx context.Context, store *restored.Store, arguments []string) error {
	flags := flag.NewFlagSet("admit", flag.ContinueOnError)
	from := flags.String("from", restored.LabelRestored, "label for those whose grid nothing tells")
	if err := flags.Parse(arguments); err != nil {
		return err
	}
	if flags.NArg() != 2 {
		return errors.New("admit takes the list homeworldz-oar wrote and a file to write")
	}
	content, err := os.ReadFile(flags.Arg(0))
	if err != nil {
		return err
	}
	var list struct {
		Archive  string             `json:"archive"`
		Creators []restored.Creator `json:"creators"`
	}
	if err := json.Unmarshal(content, &list); err != nil {
		return fmt.Errorf("read %s: %w", flags.Arg(0), err)
	}
	for _, creator := range list.Creators {
		if !uuidPattern.MatchString(creator.ID) {
			return fmt.Errorf("%q is not a UUID", creator.ID)
		}
	}
	outcomes, err := store.Admit(ctx, list.Archive, *from, list.Creators)
	if err != nil {
		return err
	}
	var admitted strings.Builder
	var held []restored.Outcome
	troubles := map[string]int{}
	for _, outcome := range outcomes {
		fmt.Fprintf(&admitted, "%s %s\n", outcome.ID, restored.Shown(outcome.Username))
		state := "already known"
		if outcome.Account {
			state = "has an account here"
		} else if outcome.New {
			state = "new"
		}
		fmt.Printf("%s  %s  %d things, %s\n", outcome.ID, restored.Shown(outcome.Username), outcome.Things, state)
		if outcome.Held != "" {
			held = append(held, outcome)
		}
		if outcome.Trouble != "" {
			troubles[outcome.Trouble]++
		}
	}
	if err := os.WriteFile(flags.Arg(1), []byte(admitted.String()), 0o644); err != nil {
		return err
	}
	for trouble, count := range troubles {
		fmt.Printf("\nNo name from a home grid for %d of them: %s\n", count, trouble)
	}
	if len(held) != 0 {
		fmt.Printf("\nNames held back, because we know them under another id:\n")
		for _, outcome := range held {
			fmt.Printf("  %s claims to be %s (%s). Shown as %s, on %d things.\n",
				outcome.ID, outcome.Held, outcome.KnownAs, restored.Shown(outcome.Username), outcome.Things)
		}
		fmt.Println("If one is genuine: restored-creators approve <uuid>")
	}
	fmt.Printf("\n%d creators; the list for homeworldz-oar --creators is in %s\n", len(outcomes), flags.Arg(1))
	return nil
}

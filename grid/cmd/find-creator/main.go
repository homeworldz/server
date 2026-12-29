// find-creator finds what somebody made, wherever it is on the grid, and
// removes it if they have asked for that. docs/ARCHIVES.md is the guide.
package main

import (
	"bufio"
	"context"
	"database/sql"
	"errors"
	"fmt"
	"os"
	"os/signal"
	"path/filepath"
	"regexp"
	"sort"
	"strings"

	"github.com/homeworldz/server/grid/internal/config"
	"github.com/homeworldz/server/grid/internal/creatorcontent"
	"github.com/homeworldz/server/grid/internal/schema"
	"github.com/homeworldz/server/grid/internal/vault"
	_ "github.com/jackc/pgx/v5/stdlib"
)

const usage = `Finds what somebody made, in every running region and every inventory.

  find-creator [-config <dir>] <uuid> [--all] [--assets <file>] [--remove [-y]]
  find-creator [-config <dir>] <uuid> --kept
  find-creator [-config <dir>] <uuid> --put-back <id>|all

  --remove     remove what is listed, after asking. What somebody else built stays,
               and only their work goes out of it: parts become plain boxes, and
               surfaces blank. Only what was restored from an archive is touched,
               and nothing they own themselves
  -y, --yes    do not ask
  --all        also what is not known to have been restored
  --assets     a file of ids of textures, meshes and sounds they say are theirs.
               An archive does not tell who made those
  --kept       list what was removed in the last 30 days
  --put-back   give it back to the inventory of whoever had it
`

type options struct {
	config  string
	creator string
	scope   creatorcontent.Scope
	remove  bool
	yes     bool
	kept    bool
	putBack string
}

var uuidPattern = regexp.MustCompile(`^[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}$`)

func parse(arguments []string) (options, error) {
	chosen := options{config: "config"}
	for index := 0; index < len(arguments); index++ {
		argument := arguments[index]
		value := func() (string, error) {
			if index++; index >= len(arguments) {
				return "", fmt.Errorf("%s needs a value", argument)
			}
			return arguments[index], nil
		}
		var err error
		switch argument {
		case "-config", "--config":
			chosen.config, err = value()
		case "--all":
			chosen.scope.All = true
		case "--assets":
			var name string
			if name, err = value(); err == nil {
				chosen.scope.Assets, err = readAssets(name)
			}
		case "--remove":
			chosen.remove = true
		case "-y", "--yes":
			chosen.yes = true
		case "--kept":
			chosen.kept = true
		case "--put-back":
			chosen.putBack, err = value()
			chosen.putBack = strings.ToLower(chosen.putBack)
			if err == nil && chosen.putBack != "all" && !uuidPattern.MatchString(chosen.putBack) {
				err = errors.New("--put-back takes an id from --kept, or all")
			}
		default:
			if !uuidPattern.MatchString(strings.ToLower(argument)) || chosen.creator != "" {
				return options{}, fmt.Errorf("what is %q? See -h", argument)
			}
			chosen.creator = strings.ToLower(argument)
		}
		if err != nil {
			return options{}, err
		}
	}
	modes := 0
	for _, on := range []bool{chosen.remove, chosen.kept, chosen.putBack != ""} {
		if on {
			modes++
		}
	}
	switch {
	case chosen.creator == "":
		return options{}, errors.New("say whose work, by UUID; see -h")
	case modes > 1:
		return options{}, errors.New("--remove, --kept and --put-back are one at a time")
	case chosen.yes && !chosen.remove:
		return options{}, errors.New("-y goes with --remove")
	}
	return chosen, nil
}

var idPattern = regexp.MustCompile(`(?i)\b[0-9a-f]{8}(-[0-9a-f]{4}){3}-[0-9a-f]{12}\b`)

func readAssets(name string) ([]string, error) {
	content, err := os.ReadFile(name)
	if err != nil {
		return nil, err
	}
	ids := idPattern.FindAllString(string(content), -1)
	if len(ids) == 0 {
		return nil, fmt.Errorf("%s has no ids in it", name)
	}
	return ids, nil
}

func main() {
	for _, argument := range os.Args[1:] {
		if argument == "-h" || argument == "--help" {
			fmt.Print(usage)
			return
		}
	}
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt)
	defer stop()
	chosen, err := parse(os.Args[1:])
	if err == nil {
		err = run(ctx, chosen)
	}
	if err != nil {
		fmt.Fprintln(os.Stderr, "find-creator:", err)
		os.Exit(1)
	}
}

func run(ctx context.Context, chosen options) error {
	settings, err := config.LoadGrid(filepath.Clean(chosen.config))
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
	blobs, err := vault.NewPostgresStore(database, settings.VaultPath)
	if err != nil {
		return err
	}
	finder := creatorcontent.New(database, blobs, settings.ServiceToken)
	if chosen.kept || chosen.putBack != "" {
		return kept(ctx, finder, chosen)
	}
	found, err := finder.Find(ctx, chosen.creator, chosen.scope)
	if err != nil {
		return err
	}
	going := show(found, chosen.remove)
	if !chosen.remove {
		return nil
	}
	if going == 0 {
		fmt.Println("Nothing to remove.")
		return nil
	}
	if !chosen.yes {
		nobody := errors.New("nothing removed: there is nobody to ask. Use -y to go ahead")
		if info, err := os.Stdin.Stat(); err != nil || info.Mode()&os.ModeCharDevice == 0 {
			return nobody
		}
		fmt.Printf("Go ahead with these %d? The region owners and whoever has them will be told. [y/N] ", going)
		answer, err := bufio.NewReader(os.Stdin).ReadString('\n')
		if err != nil {
			fmt.Println()
			return nobody
		}
		if answer = strings.ToLower(strings.TrimSpace(answer)); answer != "y" && answer != "yes" {
			fmt.Println("Nothing removed.")
			return nil
		}
	}
	removed, err := finder.Remove(ctx, found, func(line string) { fmt.Println(line) })
	fmt.Printf("%d done. What they were is kept for 30 days: see --kept.\n", removed)
	return err
}

// show lists what was found, what stays last and why, and returns how many
// would go.
func show(found creatorcontent.Found, removing bool) int {
	fmt.Printf("%s (%s)\n", found.Name, found.CreatorID)
	going := 0
	left := map[creatorcontent.Reason][]creatorcontent.Thing{}
	line := func(thing creatorcontent.Thing) {
		fmt.Printf("  %-40q %-12s %s, owned by %s\n", thing.Name, thing.Kind, thing.Place, thing.Owner)
		if thing.Blanked != "" {
			fmt.Printf("      somebody else made it; theirs is %s\n", thing.Blanked)
		}
	}
	for _, thing := range found.Things {
		if thing.LeftFor != "" {
			left[thing.LeftFor] = append(left[thing.LeftFor], thing)
			continue
		}
		if going++; going == 1 {
			if removing {
				fmt.Println("To be removed, or made plain where somebody else made it:")
			} else {
				fmt.Println("Restored:")
			}
		}
		line(thing)
	}
	reasons := make([]string, 0, len(left))
	for reason := range left {
		reasons = append(reasons, string(reason))
	}
	sort.Strings(reasons)
	for _, reason := range reasons {
		fmt.Printf("Left alone, %s:\n", reason)
		for _, thing := range left[creatorcontent.Reason(reason)] {
			line(thing)
		}
	}
	if len(found.Unchecked) > 0 {
		fmt.Println("NOT CHECKED:")
		for _, region := range found.Unchecked {
			fmt.Println("  " + region)
		}
	}
	fmt.Printf("%d textures, meshes, sounds and materials are known to be theirs, besides anything uploaded here.\n", found.Assets)
	if found.Disputed > 0 {
		fmt.Printf("%d more were left out, as something here says somebody else made them.\n", found.Disputed)
	}
	if found.Uncredited > 0 {
		fmt.Printf("%d more are on the things above, and nothing says who made them. --assets can.\n", found.Uncredited)
	}
	fmt.Printf("%d found, %d left alone, %d regions not checked.\n", len(found.Things), len(found.Things)-going, len(found.Unchecked))
	return going
}

func kept(ctx context.Context, finder *creatorcontent.Finder, chosen options) error {
	if chosen.putBack != "" && chosen.putBack != "all" {
		if err := finder.PutBack(ctx, chosen.creator, chosen.putBack); err != nil {
			return err
		}
		fmt.Println("Put back. Its owner sees it when they next log in.")
		return nil
	}
	list, err := finder.ListKept(ctx, chosen.creator)
	if err != nil {
		return err
	}
	for _, thing := range list {
		if chosen.putBack == "all" {
			if err := finder.PutBack(ctx, chosen.creator, thing.ID); err != nil {
				return fmt.Errorf("%s: %w", thing.ID, err)
			}
			continue
		}
		fmt.Printf("%s  %s  %q (%s), %s, owned by %s\n", thing.ID, thing.Removed.Format("2006-01-02"),
			thing.Name, thing.Kind, thing.Place, thing.Owner)
	}
	if chosen.putBack == "all" {
		fmt.Printf("%d put back. Their owners see them when they next log in.\n", len(list))
	} else {
		fmt.Printf("%d kept.\n", len(list))
	}
	return nil
}

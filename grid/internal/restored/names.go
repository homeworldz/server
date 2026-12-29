// Package restored gives the people whose work a region archive brings here an
// account to be named by. Nobody can log in to one. Each keeps the id the
// archive gave, so what they made goes on naming them wherever it is taken.
//
// An archive is a file anyone can edit, so what it says of a person is a claim.
// The ids of a grid that has closed are known from lists the operator loads,
// and a grid that is still running is asked. A name we know under another id is
// not shown until an operator approves it.
package restored

import (
	"strings"
	"unicode"
)

const (
	LabelHypergrid = "HG"
	LabelRestored  = "Restored"

	maximumName  = 63
	maximumLabel = 16
)

// CleanName makes "First Last" of a name as an archive or another grid writes
// it, or nothing if there is no name in it. "First.Last @grid:8002" is how
// OpenSim writes a visitor's.
func CleanName(text string) string {
	if at := strings.Index(text, "@"); at >= 0 {
		text = text[:at]
	}
	if text = strings.TrimSpace(text); !strings.Contains(text, " ") {
		text = strings.Replace(text, ".", " ", 1)
	}
	var kept strings.Builder
	for _, r := range text {
		switch {
		// A label is ours to add, and a full stop parts first name from last.
		case r == '(' || r == ')' || r == '.':
		case unicode.IsSpace(r):
			kept.WriteRune(' ')
		case unicode.IsPrint(r):
			kept.WriteRune(r)
		}
	}
	words := strings.Fields(kept.String())
	name := []rune(strings.Join(words, " "))
	if len(name) > maximumName {
		name = name[:maximumName]
	}
	if NameKey(string(name)) == "" {
		return ""
	}
	return strings.TrimSpace(string(name))
}

// NameKey is a name as it is compared with others: without case, spaces or
// punctuation, and with characters that pass for each other made one.
func NameKey(name string) string {
	var key strings.Builder
	for _, r := range strings.ToLower(name) {
		switch {
		case r == '0':
			key.WriteRune('o')
		case r == '1' || r == 'l' || r == '|':
			key.WriteRune('i')
		case unicode.IsLetter(r) || unicode.IsDigit(r):
			key.WriteRune(r)
		}
	}
	return key.String()
}

// ValidLabel reports whether a label can stand in brackets after a name.
func ValidLabel(label string) bool {
	if label == "" || len(label) > maximumLabel {
		return false
	}
	for _, r := range label {
		if (r < 'a' || r > 'z') && (r < 'A' || r > 'Z') && (r < '0' || r > '9') {
			return false
		}
	}
	return true
}

// username is the account name shown as "First Last (Label)": a region splits
// it at the first full stop.
func username(name, label string) string {
	first, last, found := strings.Cut(name, " ")
	if !found {
		last = "Resident"
	}
	return first + "." + last + " (" + label + ")"
}

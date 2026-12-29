package main

import "testing"

func TestParse(t *testing.T) {
	const id = "11111111-1111-4111-8111-111111111111"
	chosen, err := parse([]string{"-config", "c", id, "--remove", "-y", "--all"})
	if err != nil || chosen.config != "c" || chosen.creator != id || !chosen.remove || !chosen.yes || !chosen.scope.All {
		t.Errorf("chosen = %+v, %v", chosen, err)
	}
	for _, wrong := range [][]string{{}, {"--remove"}, {id, "-y"}, {id, id}, {id, "--put-back"}, {id, "--put-back", "x"},
		{id, "--remove", "--kept"}, {id, "--assets", "no such file"}, {id, "--delete"}, {"julia"}} {
		if _, err := parse(wrong); err == nil {
			t.Errorf("%v was taken", wrong)
		}
	}
}

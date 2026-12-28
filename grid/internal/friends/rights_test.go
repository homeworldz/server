package friends

import "testing"

func TestSettleRights(t *testing.T) {
	for _, test := range []struct{ before, asked, want int }{
		{0, 0, 0}, {0, 1, 1}, {1, 0, 0}, {3, 1, 1}, {1, 3, 3},
		{0, 2, 3}, {1, 2, 3}, // the map just allowed
		{3, 2, 0},                       // being seen online just refused
		{1, 5, 1}, {0, 4, 0}, {3, 7, 3}, // editing objects is not kept
	} {
		if got := SettleRights(test.before, test.asked); got != test.want {
			t.Errorf("SettleRights(%d, %d) = %d, want %d", test.before, test.asked, got, test.want)
		}
	}
}

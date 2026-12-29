package restored

import (
	"bytes"
	"context"
	"encoding/xml"
	"errors"
	"fmt"
	"io"
	"net"
	"net/http"
	"net/netip"
	"net/url"
	"strings"
	"syscall"
	"time"
)

// HomeOf reads the grid and the name out of an OpenSim CreatorData, which is
// "address;First Last". The address is empty if it is not one we would contact.
func HomeOf(creatorData string) (address, name string) {
	address, name, _ = strings.Cut(creatorData, ";")
	address = strings.TrimSpace(address)
	if address != "" && !strings.Contains(address, "://") {
		address = "http://" + address
	}
	parsed, err := url.Parse(address)
	if err != nil || parsed.Host == "" || parsed.User != nil ||
		(parsed.Scheme != "http" && parsed.Scheme != "https") {
		return "", name
	}
	return parsed.Scheme + "://" + strings.ToLower(parsed.Host) + "/", name
}

// HomeGrids asks OpenSim grids who somebody is.
type HomeGrids struct{ client *http.Client }

// NewHomeGrids returns one that contacts public addresses only. The addresses
// come out of archives, which must not be able to reach this machine's network.
func NewHomeGrids() *HomeGrids {
	dialer := &net.Dialer{Timeout: 5 * time.Second,
		Control: func(_, address string, _ syscall.RawConn) error {
			end, err := netip.ParseAddrPort(address)
			if err != nil {
				return err
			}
			if !public(end.Addr()) {
				return fmt.Errorf("%s is not a public address", end.Addr())
			}
			return nil
		}}
	return &HomeGrids{client: &http.Client{
		Timeout: 8 * time.Second,
		// No proxy: it would be the one connecting, and the check above moot.
		Transport:     &http.Transport{DialContext: dialer.DialContext},
		CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse },
	}}
}

func public(address netip.Addr) bool {
	address = address.Unmap()
	shared := netip.MustParsePrefix("100.64.0.0/10")
	return address.IsGlobalUnicast() && !address.IsPrivate() && !shared.Contains(address)
}

type xmlrpcResponse struct {
	Members []struct {
		Name  string `xml:"name"`
		Value struct {
			Text   string `xml:",chardata"`
			String string `xml:"string"`
		} `xml:"value"`
	} `xml:"params>param>value>struct>member"`
}

// ErrUnknownThere is a grid's answer that it has no such user.
var ErrUnknownThere = errors.New("the grid does not know that user")

// Name asks a grid for the name of its user with this id.
func (h *HomeGrids) Name(ctx context.Context, address, id string) (string, error) {
	body := `<?xml version="1.0"?><methodCall><methodName>get_user_info</methodName><params><param><value><struct>` +
		`<member><name>userID</name><value><string>` + id + `</string></value></member>` +
		`</struct></value></param></params></methodCall>`
	request, err := http.NewRequestWithContext(ctx, http.MethodPost, address, bytes.NewBufferString(body))
	if err != nil {
		return "", err
	}
	request.Header.Set("Content-Type", "text/xml")
	response, err := h.client.Do(request)
	if err != nil {
		return "", err
	}
	defer response.Body.Close()
	if response.StatusCode != http.StatusOK {
		return "", fmt.Errorf("the grid answered %d", response.StatusCode)
	}
	var parsed xmlrpcResponse
	if err := xml.NewDecoder(io.LimitReader(response.Body, 64<<10)).Decode(&parsed); err != nil {
		return "", fmt.Errorf("read the grid's answer: %w", err)
	}
	fields := map[string]string{}
	for _, member := range parsed.Members {
		fields[member.Name] = strings.TrimSpace(member.Value.Text + member.Value.String)
	}
	name := CleanName(fields["user_firstname"] + " " + fields["user_lastname"])
	if fields["result"] != "success" || name == "" {
		return "", ErrUnknownThere
	}
	return name, nil
}

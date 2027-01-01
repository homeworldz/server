#!/usr/bin/env bash
# Runs a bot test, friends, messages, land, vehicles, outfit, materials, features or bots, against a local grid with Welcome and
# Sandbox: run-local.sh <test>
# Starts all three on their usual ports, on fresh region data, and stops them
# at the end. Needs a built region, a migrated local database and the
# LibreMetaverse build. Leaves two accounts, bota<time>.bot and
# botb<time>.bot, in the local database.
set -u
cd "$(dirname "$0")/../.."
test=${1:?friends, messages, land, vehicles, outfit, materials, features or bots}
dotnet=${DOTNET:-$HOME/.dotnet/dotnet}
region=build/vcpkg/region/homeworldz-region.exe
grid_url=http://127.0.0.1:42000
taken=$(netstat -ano | grep LISTENING | grep -E ":420(00|01|02|11|12) ")
[ -z "$taken" ] || { echo "a port is taken:"; echo "$taken"; exit 1; }

# Windows programs read these paths from inside files, so they need drive form.
work=$(cygpath -m "$(mktemp -d)")
pids=()
stop() {
    [ ! -s "$work/owners" ] || while read -r id owner; do own "$id" "$owner"; done < "$work/owners"
    kill "${pids[@]}" 2>/dev/null; wait 2>/dev/null
    echo "stopped; logs in $work"
}
own() { # region id, its owner's id or nothing
    curl -sf -o /dev/null -X PATCH "$grid_url/api/v1/provisioned-regions/$1" \
        -H "Content-Type: application/json" -H "Authorization: Bearer $token" -d "{\"ownerUserId\":\"${2:-}\"}"
}
trap stop EXIT

go build -C grid -o "$work/grid.exe" ./cmd/grid || exit 1
"$dotnet" build -c Release -v q --nologo "tools/testclient/$test/$test.csproj" || exit 1

"$work/grid.exe" -config config > "$work/grid.log" 2>&1 & pids+=($!)
for _ in $(seq 40); do curl -sf $grid_url/ready > /dev/null && break; sleep .5; done

token=$(sed -n 's/^service_token *= *//p' config/region.ini | tr -d '\r')
stamp=$(date +%d%H%M%S)
HOMEWORLDZ_BOT_PASSWORD=$(python -c "import secrets; print(secrets.token_hex(12))" | tr -d '\r')
export HOMEWORLDZ_BOT_PASSWORD
for user in bota$stamp botb$stamp; do
    curl -sf -o "$work/$user.json" -X POST $grid_url/api/v1/users -H "Content-Type: application/json" \
        -H "Authorization: Bearer $token" \
        -d "{\"username\":\"$user.bot\",\"password\":\"$HOMEWORLDZ_BOT_PASSWORD\"}" ||
        { echo "account $user.bot was not made"; exit 1; }
done
if [ "$test" = land ]; then
    # The first bot owns both regions until the end.
    bot=$(python -c "import json,sys; print(json.load(open(sys.argv[1]))['id'])" "$work/bota$stamp.json" | tr -d '\r')
    curl -sf $grid_url/api/v1/provisioned-regions -H "Authorization: Bearer $token" | python -c "import json,sys
for r in json.load(sys.stdin)['regions']:
    if r['name'] in ('Welcome', 'Sandbox'): print(r['id'], r.get('ownerUserId') or '')" | tr -d '\r' > "$work/owners"
    while read -r id _; do own "$id" "$bot" || { echo "region $id was not given to the bot"; exit 1; }; done < "$work/owners"
fi

start_region() { # config name, region name in config/regions.json
    sed "s|^data_path.*|data_path = $work/$1|" "config/$1.ini" > "$work/$1.ini"
    local id key
    read -r id key < <(python -c "import json,sys
r = [r for r in json.load(open('config/regions.json')) if r['name'] == sys.argv[1]][0]
print(r['id'], r['accessKey'])" "$2" | tr -d '\r')
    "$region" --config "$work/$1.ini" --region-id "$id" --access-key "$key" > "$work/$1.log" 2>&1 & pids+=($!)
}
start_region region Welcome
start_region region-second Sandbox
for port in 42001 42011; do
    up=
    for _ in $(seq 60); do curl -sf http://127.0.0.1:$port/ready > /dev/null && { up=1; break; }; sleep .5; done
    [ -n "$up" ] || { echo "no region on $port"; tail -3 "$work"/region*.log; exit 1; }
done
sleep 3

"$dotnet" "tools/testclient/$test/bin/Release/net10.0/$test.dll" \
    $grid_url/login "bota$stamp.bot" "botb$stamp.bot" > "$work/bots.log" 2>&1
result=$?
grep -E "^(PASS|FAIL|ALL|A in|login|asked|[0-9]+ FAILED)" "$work/bots.log"
sed -n '/Unhandled/,$p' "$work/bots.log"
exit $result

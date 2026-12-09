#!/bin/sh

./server &
server=$!
trap 'kill "$server" 2>/dev/null; wait "$server"; exit 1' 1 2 15

sleep 1
if ! kill -0 "$server" 2>/dev/null; then
    wait "$server"
    exit 1
fi

./client x &
first=$!
./client y &
second=$!

result=0
wait "$first" || result=1
wait "$second" || result=1
wait "$server" || result=1
exit "$result"

#!/bin/bash

# Start the given image and make sure that the API answers a simple request

set -e

image=${1:-swr:web}
container=$(docker run -d -p 127.0.0.1::80 "$image")
trap 'docker rm -f "$container" > /dev/null' EXIT

address=$(docker port "$container" 80/tcp | head -n1)
url="http://$address/api/simple?inflation=us_inflation&years=30&wr=4&start=1871&end=2024&portfolio=us_stocks:60;us_bonds:40;"

if ! response=$(curl -sS --fail --max-time 3 --retry 10 --retry-delay 1 --retry-all-errors "$url"); then
    docker logs "$container"
    exit 1
fi

echo "$response"

# Fails if the response is not valid JSON or if the API returned an error
jq -e '.results.error == false' <<< "$response"

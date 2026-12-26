#!/bin/bash

# Build the image locally. The published images are built by GitHub Actions.
docker build -f build/Dockerfile.web -t swr:web .

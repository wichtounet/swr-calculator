Safe Withdrawal Rate (SWR) Calculator
=====================================

.. image:: https://github.com/wichtounet/swr-calculator/actions/workflows/make.yml/badge.svg
   :target: https://github.com/wichtounet/swr-calculator/actions/workflows/make.yml
   :alt: Linux Build

.. image:: https://img.shields.io/badge/License-MIT-yellow.svg
   :target: https://opensource.org/licenses/MIT
   :alt: MIT License

This tool lets you compute the success rate of many different withdrawal rates and portfolios.

[This blog post](https://thepoorswiss.com/updated-trinity-study/) provides the background for what is about.

Tests
-----

Run the unit tests with ``make test``, from the root of the repository. They use `doctest <https://github.com/doctest/doctest>`_, which is included in the ``test`` folder.

Releases
--------

Each push to master is automatically released as a new patch version, once the build passes. The Docker image is published as ``ghcr.io/wichtounet/swr``, with the version number and ``web`` (latest) as tags. For a new minor or major version, run the "Linux Build" workflow manually on master.

Note: The docker image is experimental

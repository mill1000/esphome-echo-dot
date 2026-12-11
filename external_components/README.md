# external_components/

Device-specific components for the biscuit satellite, loaded via ESPHome's
`external_components` mechanism (PLAN.md §3).

This directory also **overrides selected ESPHome internal components** for
the host target — the supported way to replace a bundled component is to
declare the same component name here (ESPHome docs: "Bundled components can
be overridden using this feature"). The set of components that must be
overridden for the voice-assistant path on this build is recorded in
`docs/M0.md` and implemented across M3–M7.

Layout: one subdirectory per component, each with `__init__.py` and its C++
sources.

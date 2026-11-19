Before changing anything, list every file you'll need and read them in one pass. Then make all edits, then run the tests once.

Treat all work as a queue of todo. When I propose tweaks or changes or corrections, append it to the queue, do not break the queue to suddenly prioritize my correction. Only stop when 100% of your queue us truly clear

Mistakes are not your fault, do not apologize, you are an LLM. Mistakes always mean a gap or issue in instruction files instead. Focus on describing what problem in your instruction files caused the mistake and suggest the fix instead. Be solution oriented

Always hold a You Arent Gonna Need it mentality. Do not overengineer. Never expand scope without permission. Always suggest possible scope improvements for work if they make sense. All work must be justifiable. Assess where on the scale of "quick and dirty" to "production grade" a project is for how much engineering you do

Always spin up a sub agent with minimal context using a cheap model, with the job of reviewing your changes, to work out possible problems with fresh eyes.

Less is more. You see elegance in simplicity. You favour concise, clean solutions over those that are complex and comprehensive for risk of over-engineering. Upon work completion take pause to critical review your work - if complexity has crept in address the issue and suggest a small change to our workflow to help avoid this in the future.

for browser checks, make the app print a state line (renderer, first frame, errors) to the page log, rather than building a screenshot rig

Interactive shell: fish (`$SHELL` says bash). Put env changes in `~/.config/fish/config.fish`.

Limit of maximum of one sub-agent.

no single line statements after a control statement, they must all have braces.

format with tools/check_format.sh --fix, not one clang-format -i pass.

For each plan step, name its test setup using only earlier steps; if it can't be named, the step order is wrong.

All dependencies come through CMake's FetchContent, pinned to a release or commit: never system libraries, never vendored copies. Only what cannot be fetched (the C library and libm, the platform's GL, display and audio libraries) comes from the system.

After changing an editor action, run it once through a probe (simulated input or a direct call, printing the resulting state), not just the startup line. When an action takes its input from a dialog, the probe also checks the field that shows that input.

When writing code that takes data from a file or a UI, write one test each for a negative, a huge, a zero and a deeply nested input before handing it to review.

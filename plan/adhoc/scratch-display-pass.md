# Display pass measurements

Add a bounded `--paint-passes` mode to `text_grid_bench`, timing each individual
paint pass over twenty scroll repaints at five framebuffer sizes. Report the maximum
observed pass, with initial painting measured separately. Allocation and dirtying
stay outside timed intervals. Check completion and pass counts, build with GCC and
Clang, and smoke before requesting a quiet measurement window from the lead.

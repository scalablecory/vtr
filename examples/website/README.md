# website

The project's website: static files for GitHub Pages, which nothing else depends on. The
first page shows hello-web's program beside the recorded screen of the machine that boots
from it, and `theme-studio/` is the [theme studio](../theme-studio/README.md).

`make_site.py` makes it in a directory. What the page repeats from the tree (the program,
the sizes, the notice, what the recorded screen says) is read from the tree then, and
anything that it does not find ends the run.

Not a font family: tests/fonts puts this file on /sys under two directories of fonts/, one of a
plain name and one of a name too long for a family id, so that each is a directory without
family.txt, which the catalog's reader must pass over at any read and at the count's bound.

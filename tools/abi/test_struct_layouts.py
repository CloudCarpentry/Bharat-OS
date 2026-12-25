import sys
import unittest
from pathlib import Path

sys.path[:0] = [str(Path(__file__).resolve().parent), str(Path(__file__).resolve().parents[2])]

from pycparser import c_parser

from check_struct_layouts import StructVisitor


def fields_of(members):
    visitor = StructVisitor()
    visitor.visit(c_parser.CParser().parse(
        "typedef unsigned int uint32_t; typedef unsigned long long uint64_t;"
        "typedef struct { uint32_t first; %s uint32_t last; } args_t;" % members))
    return visitor.structs["args_t"]["fields"]


class TestStructLayouts(unittest.TestCase):
    def test_unnamed_union_keeps_the_abi_of_its_first_member(self):
        fields = fields_of("union { uint64_t reserved0; struct { uint32_t a; uint32_t b; }; };")
        self.assertEqual(fields, fields_of("uint64_t reserved0;"))

    def test_union_member_must_not_grow_the_structure(self):
        with self.assertRaises(ValueError):
            fields_of("union { uint32_t reserved0; struct { uint32_t a; uint32_t b; }; };")

    def test_union_member_of_unknown_size_is_refused(self):
        with self.assertRaises(ValueError):
            fields_of("union { uint64_t reserved0; uint32_t *a; };")


if __name__ == "__main__":
    unittest.main()

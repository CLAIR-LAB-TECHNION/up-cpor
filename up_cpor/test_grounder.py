"""Unit tests for formula compilation to RPN (``UpCporConverter._compile_to_rpn``).

Run with ``pytest up_cpor/test_grounder.py`` (outside the default ``tests/`` collection).
"""
import unittest

import unified_planning as up
from unified_planning.shortcuts import And, BoolType, Fluent, Implies, Not, Or

from up_cpor.problem_grounder import OP_AND, OP_NOT, OP_OR, UpCporConverter


class TestCompileToRpn(unittest.TestCase):

    @classmethod
    def setUpClass(cls):
        up.shortcuts.get_environment()
        cls.f_A = Fluent('A', BoolType())
        cls.f_B = Fluent('B', BoolType())
        cls.f_C = Fluent('C', BoolType())
        cls.f_Missing = Fluent('Missing', BoolType())
        cls.compiler = UpCporConverter()
        cls.compiler.fluent_to_id = {"A": 0, "B": 1, "C": 2}

    def test_conjunction(self):
        self.assertEqual(self.compiler._compile_to_rpn(And(self.f_A, self.f_B)), [0, 1, OP_AND])

    def test_n_ary_disjunction_is_left_folded(self):
        self.assertEqual(self.compiler._compile_to_rpn(Or(self.f_A, self.f_B, self.f_C)),
                         [0, 1, OP_OR, 2, OP_OR])

    def test_nested_formula(self):
        self.assertEqual(self.compiler._compile_to_rpn(And(self.f_A, Not(Or(self.f_B, self.f_C)))),
                         [0, 1, 2, OP_OR, OP_NOT, OP_AND])

    def test_single_argument_conjunction(self):
        self.assertEqual(self.compiler._compile_to_rpn(And(self.f_A)), [0])

    def test_unknown_fluent_raises(self):
        with self.assertRaises(ValueError):
            self.compiler._compile_to_rpn(And(self.f_A, self.f_Missing))

    def test_implication(self):
        self.assertEqual(self.compiler._compile_to_rpn(Implies(self.f_A, self.f_B)),
                         [0, OP_NOT, 1, OP_OR])


if __name__ == '__main__':
    unittest.main()

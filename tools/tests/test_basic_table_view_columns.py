# SPDX-License-Identifier: GPL-3.0-only
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BASIC_TABLE_VIEW = (
    ROOT
    / "src/framework/uicomponents/qml/Muse/UiComponents/LegacyTreeView/BasicTableView.qml"
)


class BasicTableViewColumnStructureTests(unittest.TestCase):
    def test_qt610_column_default_property_is_separate_list(self):
        text = BASIC_TABLE_VIEW.read_text(encoding="utf-8")
        self.assertIn("default property list<QtObject> __columns", text)
        self.assertNotIn("default property alias __columns: root.data", text)

    def test_declared_columns_register_on_completed(self):
        text = BASIC_TABLE_VIEW.read_text(encoding="utf-8")
        self.assertIn("Component.onCompleted:", text)
        self.assertIn("for (var i = 0; i < __columns.length; ++i)", text)
        self.assertIn("addColumn(column)", text)


if __name__ == "__main__":
    unittest.main()
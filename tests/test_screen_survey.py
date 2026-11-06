"""CSV quoting/grouping and incomplete-output checks for the scene review helper."""
import csv
import importlib.util
from pathlib import Path
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("screen_survey", Path(__file__).parents[1] / "tools/screen_survey.py")
survey = importlib.util.module_from_spec(spec)
spec.loader.exec_module(survey)


class SurveyMarkdown(unittest.TestCase):
    def test_grouping_across_runs_and_files_with_quoted_rectangles(self):
        with tempfile.TemporaryDirectory() as tmp:
            paths = [Path(tmp) / name for name in ("opening.csv", "resume.csv")]
            for path, ranges in zip(paths, ([(1, 3), (8, 8)], [(20, 24)])):
                with path.open("w", newline="") as out:
                    writer = csv.writer(out)
                    writer.writerow(["first_frame", "last_frame", "scene_key", "top", "bottom", "single_screen", "shot"])
                    for first, last in ranges:
                        writer.writerow([first, last, "eu:map=12", 'TextBox rect=16,8,224,40 text=yes "quoted"',
                                         "BG=2+3", f"bottom@{first}..{last}", "/tmp/a shot.png"])
            text = survey.markdown(paths)
            self.assertEqual(text.count("## `eu:map=12`"), 1)
            self.assertEqual(text.count("- [ ]"), 3)
            self.assertIn("frames 8–8 (1)", text)
            self.assertIn('rect=16,8,224,40 text=yes "quoted"', text)
            self.assertIn("[both screens](</tmp/a shot.png>)", text)
            self.assertIn("resume.csv, frames 20–24", text)

    def test_empty_inventory(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "empty.csv"
            path.write_text("first_frame,last_frame,scene_key,top,bottom,single_screen,shot\n")
            self.assertIn("No two-screen content runs.", survey.markdown([path]))

    def test_incomplete_row_rejected(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "partial.csv"
            path.write_text("first_frame,last_frame,scene_key,top,bottom,single_screen,shot\n1,9,eu:map=12")
            with self.assertRaisesRegex(ValueError, "incomplete CSV row"):
                survey.markdown([path])


if __name__ == "__main__":
    unittest.main()

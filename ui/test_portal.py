"""Render the real service templates without starting controllers or worker threads."""
import ast
import unittest
from pathlib import Path

from flask import Flask, render_template_string

ROOT = Path(__file__).resolve().parents[1]


class PortalTest(unittest.TestCase):
    def test_standalone_templates(self):
        for service in ('camera-toggle', 'door-lock-toggle', 'hardware-monitor',
                        'audit-viewer', 'admin-portal'):
            with self.subTest(service=service):
                folder = ROOT / service
                app = Flask(service, root_path=str(folder))
                tree = ast.parse((folder / 'app.py').read_text())
                template = next(ast.literal_eval(node.value) for node in tree.body
                                if isinstance(node, ast.Assign)
                                and getattr(node.targets[0], 'id', '') in ('PAGE', 'PAGE_TEMPLATE'))
                with app.test_request_context('/'):
                    html = render_template_string(template, cameras=[], doors=[], monitors=[],
                                                  entries=[], audit_recent=[], group_name='default')
                self.assertIn('data-gf-tool="unifi"', html)
                self.assertIn('id="gf-main"', html)
                for asset in ('portal.css', 'navigation.js', 'emblem.png'):
                    url = '/static/grace/' + asset
                    self.assertIn('"' + url + '"', html)
                    with app.test_client().get(url) as response:
                        self.assertEqual(response.status_code, 200)

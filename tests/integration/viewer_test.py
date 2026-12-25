# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Watches the tabs of `t1000 serve` as a viewer does, over both connections.

For the variables see serve_test.py.
"""
import unittest

import api_test
from check_test import COLOR


def color_at(about, pixels, x, y):
    """Red, green and blue of a pixel of a "bgra" picture."""
    start = (y * about["width"] + x) * 4
    blue, green, red, _ = pixels[start:start + 4]
    return red, green, blue


class ViewerTestCase(api_test.ApiTestCase):
    def serve_web(self):
        return self.serve_api(api={"websocket": {"enabled": True}})

    def show(self, client, path):
        """Open a page in a new tab."""
        session, tab = self.open_tab(client)
        client.call("tab.goto", tab=tab, url=self.server.url(path))
        return session, tab

    def watch(self, viewer, tab, **wishes):
        return viewer.call("pictures.subscribe", tab=tab, **wishes)["subscription"]

    def picture_with(self, viewer, x, y, color):
        """Look at pictures until one has this color there."""
        while True:
            about, pixels = viewer.next_picture()
            if color_at(about, pixels, x, y) == color:
                return about


class WatchTest(ViewerTestCase):
    def test_shows_the_pixels_of_a_still_page(self):
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/color")
        # The second one comes long after the page has drawn itself.
        for name in ("one", "two"):
            viewer = self.connect(name, "person")
            self.watch(viewer, tab)
            about = self.picture_with(viewer, 640, 400, COLOR)
            self.assertEqual((about["width"], about["height"], about["format"]),
                             (1280, 800, "bgra"))
            self.assertEqual((about["page_width"], about["page_height"]), (1280, 800))
        self.assert_stops(service)

    def test_shows_images_over_the_websocket(self):
        service = self.serve_web()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/color")
        viewer = self.connect_web()
        self.watch(viewer, tab, max_width=640)
        about, image = viewer.next_picture()
        self.assertEqual((about["width"], about["height"], about["format"]),
                         (640, 400, "jpeg"))
        self.assertTrue(image.startswith(b"\xff\xd8\xff") and image.endswith(b"\xff\xd9"))
        self.assert_stops(service)

    def test_follows_changes_of_the_tab(self):
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/")
        viewer = self.connect("viewer", "person")
        self.watch(viewer, tab)
        viewer.next_picture()
        agent.call("tab.goto", tab=tab, url=self.server.url("/color"))
        self.picture_with(viewer, 640, 400, COLOR)
        agent.call("tab.resize", tab=tab, width=400, height=300, scale=2)
        while (about := viewer.next_picture()[0])["page_width"] != 400:
            pass
        self.assertEqual((about["width"], about["height"], about["page_height"]),
                         (800, 600, 300))
        agent.call("tab.close", tab=tab)
        with self.assertRaisesRegex(ConnectionError, "the tab is gone"):
            while True:
                viewer.next_picture()
        self.assert_stops(service)

    def test_a_blindfold_is_for_agents(self):
        service = self.serve_api()
        agent = self.connect("agent")
        session, tab = self.show(agent, "/")
        viewer = self.connect("viewer", "person")
        self.watch(viewer, tab)
        self.watch(agent, tab)
        viewer.call("blindfold.on", session=session)
        viewer.call("tab.goto", tab=tab, url=self.server.url("/color"))
        self.picture_with(viewer, 640, 400, COLOR)
        self.assert_fails("blindfolded", agent.call, "pictures.subscribe", tab=tab)
        # What the agent has got until now is from before.
        while agent.others:
            message = agent.others.pop(0)
            if message["method"] == "picture":
                about = message["params"]
                pixels = agent.carrier.take_picture(about)
                self.assertNotEqual(color_at(about, pixels, 640, 400), COLOR)
        self.assert_stops(service)


if __name__ == "__main__":
    unittest.main()

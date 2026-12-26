# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""The mouse pointer of a session, as real pages see it.

For the variables see serve_test.py.
"""
import unittest

import viewer_test

# 60 boxes of 20 pixels side by side, from the left edge to 1200, and a log of what the mouse
# does: "in" for each box it enters, with its number, and "move", "down", "up" and "click" with
# the place.
BOXES = """<!doctype html><title>boxes</title><style>
* { margin: 0 } html { background: rgb(1, 2, 3) } body { height: 800px }
i { position: absolute; top: 200px; width: 20px; height: 100px }
</style><body><script>
let log = [], frames = 0;
const take = () => log.splice(0);
for (let i = 0; i < 60; ++i) {
  const box = document.createElement("i");
  box.style.left = i * 20 + "px";
  box.onmouseenter = () => log.push(["in", i]);
  document.body.append(box);
}
for (const kind of ["move", "down", "up"])
  addEventListener("mouse" + kind, event =>
      log.push([kind, event.clientX, event.clientY, performance.now(), frames]));
addEventListener("click", event => log.push(["click", event.clientX, event.clientY]));
const draw = () => { ++frames; requestAnimationFrame(draw) };
draw();
</script>"""


class PointerTest(viewer_test.ViewerTestCase):
    def setUp(self):
        super().setUp()
        self.server.pages["/boxes"] = BOXES

    def take(self, client, tab, kind):
        """What the page has logged of this kind since the last time, and forget all of it."""
        log = client.call("page.run", tab=tab, script="take()")["value"]
        return [entry[1:] for entry in log if entry[0] == kind]

    def test_passes_all_that_lies_on_its_way(self):
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/boxes")
        agent.call("page.click", tab=tab, x=10, y=250)
        self.take(agent, tab, "in")
        agent.call("page.click", tab=tab, x=1190, y=250)
        self.assertEqual(self.take(agent, tab, "in"), [[i] for i in range(1, 60)])
        agent.call("page.click", tab=tab, x=10, y=250)
        self.assertEqual(self.take(agent, tab, "in"), [[i] for i in reversed(range(59))])
        self.assert_stops(service)

    def test_comes_in_from_the_edge_and_is_the_same_in_all_tabs(self):
        service = self.serve_api()
        agent = self.connect("agent")
        session, tab = self.show(agent, "/boxes")
        agent.call("page.click", tab=tab, x=640, y=60)
        first, *_, last = self.take(agent, tab, "move")
        self.assertEqual(first[0], 640)
        self.assertLessEqual(first[1], 10)
        self.assertEqual(last[:2], [640, 60])
        other = agent.call("tab.open", session=session, width=700, height=400)["tab"]
        self.go(agent, other, "/boxes")
        agent.call("page.click", tab=other, x=640, y=160)
        moves = self.take(agent, other, "move")
        self.assertTrue(60 <= moves[0][1] <= 70, moves)
        self.assertEqual({x for x, *_ in moves}, {640})
        # Outside of the smaller view, so it comes in where it is nearest.
        agent.call("page.click", tab=tab, x=1200, y=160)
        agent.call("page.click", tab=other, x=600, y=160)
        x, y, *_ = self.take(agent, other, "move")[0]
        self.assertTrue(689 <= x < 700 and y == 160, (x, y))
        self.assert_stops(service)

    def test_agents_go_on_where_a_person_was(self):
        service = self.serve_api()
        agent = self.connect("agent")
        session, tab = self.show(agent, "/boxes")
        agent.call("page.click", tab=tab, x=10, y=250)
        viewer = self.connect("viewer", "person")
        person = viewer_test.Person(self, viewer, tab)
        viewer.call("events.subscribe", prefixes=["input."])
        viewer.call("blindfold.on", session=session)
        person.click(1000, 50)
        while viewer.next_event()["name"] != "input.click":
            pass
        viewer.call("blindfold.off", session=session)
        # A page from under a blindfold is not for scripts, so it has to load again.
        self.go(agent, tab, "/boxes")
        agent.call("page.click", tab=tab, x=10, y=50)
        moves = self.take(agent, tab, "move")
        self.assertTrue(985 <= moves[0][0] < 1000, moves[0])
        self.assertEqual({y for _, y, *_ in moves}, {50})
        self.assert_stops(service)

    def test_a_click_takes_a_moment_which_the_seed_decides(self):
        service = self.serve_api()
        agent = self.connect("agent")

        def pauses(**options):
            opened = agent.call("session.open", **options)
            tab = agent.call("tab.open", session=opened["session"])["tab"]
            self.go(agent, tab, "/boxes")
            told = [pause for x in (300, 500, 700)
                    for pause in agent.call("page.click", tab=tab, x=x, y=400)["pauses_ms"]]
            told += agent.call("page.click", tab=tab, x=700, y=400, count=2)["pauses_ms"]
            log = agent.call("page.run", tab=tab, script="take()")["value"]
            downs = [entry for entry in log if entry[0] == "down"]
            ups = [entry for entry in log if entry[0] == "up"]
            for down, up, pause in zip(downs, ups, told):
                # The way to the page takes some milliseconds, not always as many.
                self.assertGreater(up[3] - down[3], pause / 2)
                self.assertGreater(up[4], down[4], "the page has drawn once")
            self.assertEqual(sum(entry[0] == "click" for entry in log), 5)
            agent.call("session.close", session=opened["session"])
            return opened["seed"], told

        seed, told = pauses(seed=7)
        self.assertEqual(seed, 7)
        self.assertEqual(len(told), 6)
        self.assertTrue(all(40 <= pause <= 90 for pause in told), told)
        self.assertEqual(pauses(seed=7), (7, told))
        self.assertNotEqual(pauses(seed=8), (8, told))
        seed, told = pauses()
        self.assertEqual(pauses(seed=seed), (seed, told))
        self.assert_stops(service)

    def test_drags_as_a_person_does(self):
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/boxes")
        agent.call("page.click", tab=tab, x=10, y=50)
        self.take(agent, tab, "in")
        agent.call("page.drag", tab=tab, x=10, y=250, to_x=410, to_y=250)
        log = agent.call("page.run", tab=tab, script="take()")["value"]
        down = next(i for i, entry in enumerate(log) if entry[0] == "down")
        self.assertGreater(sum(entry[0] == "move" for entry in log[:down]), 10, "on its way")
        self.assertEqual([entry[1] for entry in log[down:] if entry[0] == "in"],
                         list(range(1, 21)))
        self.assertEqual(log[-2][:3], ["up", 410, 250])
        self.assert_stops(service)


if __name__ == "__main__":
    unittest.main()

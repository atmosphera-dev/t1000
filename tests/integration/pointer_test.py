# SPDX-FileCopyrightText: 2026 Alex Indigo
# SPDX-License-Identifier: AGPL-3.0-or-later
"""The mouse pointer of a session, as real pages see it.

For the variables see serve_test.py.
"""
import re
import unittest

import viewer_test
from serve_test import WITH_RECORDER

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
      log.push([kind, event.clientX, event.clientY, event.timeStamp, frames]));
addEventListener("click", event => log.push(["click", event.clientX, event.clientY]));
const draw = () => { ++frames; requestAnimationFrame(draw) };
draw();
</script>"""

# "File" opens a list below it, and "Export" in that one beside it. Both close when the mouse is
# in neither, so the way to "PDF" leads along "Export".
MENU = """<!doctype html><title>menu</title><style>
* { margin: 0 } html { background: rgb(1, 2, 3) } body { height: 800px }
div { position: absolute; background: #ddd } .closed { display: none }
#file { left: 100px; top: 0; width: 80px; height: 30px }
#list { left: 100px; top: 30px; width: 200px; height: 30px }
#more { left: 300px; top: 30px; width: 200px; height: 300px }
#pdf { left: 0; top: 270px; width: 200px; height: 30px }
</style><body><div id=file>File</div><div id=list class=closed>Export</div>
<div id=more class=closed><div id=pdf>PDF</div></div><script>
const show = (id, open) => document.getElementById(id).classList.toggle("closed", !open);
let chosen = 0;
pdf.onclick = () => ++chosen;
addEventListener("mousemove", ({target}) => {
  if (target === file) show("list", true);
  else if (target === list) show("more", true);
  else if (!more.contains(target)) { show("list", false); show("more", false) }
});
</script>"""

# Draws where the mouse goes.
CANVAS = """<!doctype html><title>canvas</title><style>* { margin: 0 }</style>
<canvas id=paper width=800 height=600></canvas><script>
const pen = paper.getContext("2d");
let last;
pen.lineWidth = 6;
paper.onmousemove = ({clientX: x, clientY: y}) => {
  if (last) { pen.beginPath(); pen.moveTo(...last); pen.lineTo(x, y); pen.stroke() }
  last = [x, y];
};
const isDrawn = (x, y) => pen.getImageData(x, y, 1, 1).data[3] > 0;
</script>"""

# Buttons that do not wait for a whole click, or are not there when it comes. "said" has what
# happened to them. The last one is in a frame, far below what the tab shows.
BUTTONS = """<!doctype html><title>buttons</title><style>
* { margin: 0 } button { position: absolute; left: 100px; width: 200px; height: 30px }
#list { position: absolute; left: 100px; top: 215px; background: #ddd } .closed { display: none }
iframe { position: absolute; top: 3000px; height: 100px }
</style>
<button style="top: 0" id=plain><b>Plain</b></button>
<button style="top: 50px" id=down>Down</button><button style="top: 100px" id=up>Up</button>
<button style="top: 150px" id=away>Away</button><button style="top: 200px" id=menu>Menu</button>
<div id=list class=closed><button style="position: static">Red</button><br>
<button style="position: static">Blue</button></div>
<button style="top: 300px" id=off disabled>Off</button>
<label style="position: absolute; top: 350px"><input type=checkbox id=box>Agree</label>
<div id=host style="position: absolute; top: 400px"><b>Slotted</b></div>
<iframe srcdoc="<style>* { margin: 0 }</style><button>Framed</button>"></iframe>
<script>
let said = [];
const inner = host.attachShadow({mode: "open"});
inner.innerHTML = `<button style="width: 200px; height: 30px"><slot></slot></button>`;
inner.firstChild.addEventListener("click", () => said.push("slotted click"));
const on = (id, kind, act) =>
    document.getElementById(id).addEventListener(kind, act ?? (() => said.push(id + " " + kind)));
for (const id of ["plain", "down", "up", "away", "off", "box"]) on(id, "click");
on("down", "mousedown", () => { said.push("down mousedown"); down.remove() });
on("up", "mouseup");
on("away", "mousedown", () => { away.style.left = "600px" });
on("menu", "mousedown", () => list.classList.remove("closed"));
list.onmouseup = event => said.push("chose " + event.target.textContent);
document.querySelector("iframe").onload = ({target}) =>
    target.contentDocument.querySelector("button").onclick = () => said.push("framed click");
</script>"""

# The tooltip of "Help" covers "Save", which is right below it.
TIP = """<!doctype html><title>tip</title><style>
* { margin: 0 } button { position: absolute; left: 500px; width: 100px; height: 30px }
#help { top: 200px } #save { top: 230px }
#tip { position: absolute; display: none; left: 480px; top: 215px; width: 200px; height: 80px;
       background: #ffd; z-index: 1 }
#help:hover + #tip, #tip:hover { display: block }
</style><button id=help>Help</button>
<div id=tip class=hint>Saves the file</div><button id=save>Save</button><script>
let saved = 0;
save.onclick = () => ++saved;
</script>"""


class PointerTest(viewer_test.ViewerTestCase):
    def setUp(self):
        super().setUp()
        self.server.pages.update({"/boxes": BOXES, "/menu": MENU, "/canvas": CANVAS,
                                  "/buttons": BUTTONS, "/tip": TIP,
                                  "/gap": TIP.replace("230px", "400px")})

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
        viewer.call("control.take", session=session)
        viewer.call("blindfold.on", session=session)
        person.click(1000, 50)
        while viewer.next_event()["name"] != "input.click":
            pass
        viewer.call("control.give", session=session)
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
            # The last but one is between the two clicks of the double click.
            is_down = told[:4] + told[5:]
            self.assertEqual((len(downs), len(ups)), (len(is_down), len(is_down)))
            for down, up, pause in zip(downs, ups, is_down):
                # By the clock of the browser. Times in pages are a little coarse.
                self.assertGreaterEqual(up[3] - down[3], pause - 1)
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

    def act(self, client, tab, name, action):
        """Does it to the element with this name, and returns the whole result."""
        text = client.call("page.read", tab=tab, full=True)["text"]
        (line,) = [line for line in text.splitlines() if f' "{name}"' in line and "[ref" in line]
        return client.call("page.act", tab=tab, ref=re.search(r"\be\d+\b", line)[0],
                           action=action)

    def test_clicks_as_a_person_does(self):
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/buttons")

        def click(name):
            result = self.act(agent, tab, name, "click")
            self.assertEqual(len(result["pauses_ms"]), 1)
            said = agent.call("page.run", tab=tab, script="said.splice(0)")["value"]
            return result.get("note"), said

        for name, happens in {"Plain": ["plain click"], "Up": ["up mouseup", "up click"],
                              "Agree": ["box click"], "Framed": ["framed click"],
                              "Slotted": ["slotted click"],
                              "Plain ": ["plain click"]}.items():
            with self.subTest(name):
                note, said = click(name.strip())
                self.assertIsNone(note)
                self.assertEqual(said, happens)
        note, said = click("Down")
        self.assertIn('went down on <button id="down"> "Down", but up on <html>, so the element '
                      "got no click", note)
        self.assertEqual(said, ["down mousedown"])
        note, said = click("Away")
        self.assertIn('went down on <button id="away"> "Away", but up on <html>', note)
        self.assertEqual(said, [])
        note, said = click("Off")
        self.assertIn("may be disabled", note)
        self.assertEqual(said, [])
        note, said = click("Menu")
        self.assertIn('but up on <button> "Red"', note)
        self.assertEqual(said, ["chose Red"])
        agent.call("page.drag", tab=tab, x=110, y=205, to_x=120, to_y=260)
        self.assertEqual(agent.call("page.run", tab=tab, script="said")["value"], ["chose Blue"])
        self.assert_stops(service)

    def test_hits_what_has_opened_on_the_way(self):
        service = self.serve_api()
        agent = self.connect("agent")
        for pointer in ("direct", "natural"):
            with self.subTest(pointer):
                self.check_tip(agent, pointer)
        self.assert_stops(service)

    def check_tip(self, agent, pointer):
        session = agent.call("session.open", pointer=pointer, seed=3)["session"]
        tab = agent.call("tab.open", session=session)["tab"]
        self.go(agent, tab, "/tip")

        def note_and_saved(action):
            agent.call("page.move", tab=tab, x=550, y=10)
            note = self.act(agent, tab, "Save", action).get("note")
            return note, agent.call("page.run", tab=tab, script="saved")["value"]

        self.assertEqual(note_and_saved("press")[1], 1)
        note, saved = note_and_saved("click")
        self.assertEqual(saved, 1)
        self.assertTrue(note.startswith('<div id="tip" class="hint"> "Saves the file" got the '
                                        "click, and not the element"), note)
        self.go(agent, tab, "/gap")
        note, saved = note_and_saved("click")
        self.assertEqual(saved, 1)
        self.assertIsNone(note)

    def test_moves_as_a_person_does(self):
        service = self.serve_api(input={"pointer": "natural"})
        agent = self.connect("agent")

        def way(**options):
            """All that a page notices of some clicks, without the times."""
            opened = agent.call("session.open", **options)
            tab = agent.call("tab.open", session=opened["session"])["tab"]
            self.go(agent, tab, "/boxes")
            told = [agent.call("page.click", tab=tab, x=x, y=y)["pauses_ms"]
                    for x, y in ((900, 600), (300, 150))]
            told.append(agent.call("page.click", tab=tab, x=310, y=150, count=2)["pauses_ms"])
            log = agent.call("page.run", tab=tab, script="take()")["value"]
            agent.call("session.close", session=opened["session"])
            return told, [entry[:3] for entry in log if entry[0] != "in"]

        told, log = way(seed=7)
        self.assertEqual([len(pauses) for pauses in told], [1, 1, 3])
        self.assertEqual([entry[0] for entry in log].count("click"), 4)
        self.assertEqual(way(seed=7, pointer="natural"), (told, log))
        self.assertNotEqual(way(seed=8), (told, log))
        moves = [(x, y) for kind, x, y in log if kind == "move"]
        begin, end = moves.index((900, 600)), moves.index((300, 150))
        gaps = [abs(b[0] - a[0]) for a, b in zip(moves[begin:end], moves[begin + 1:end + 1])]
        self.assertGreater(max(gaps), 3 * max(gaps[0], gaps[-1], 1), "slow at both ends")
        straight = way(seed=7, pointer="direct")[1]
        self.assertIn(["move", 892, 594], straight)
        self.assert_stops(service)

    @unittest.skipUnless(WITH_RECORDER, "built without the recorder")
    def test_a_recording_tells_the_pauses(self):
        service = self.serve_api()
        agent = self.connect("agent")
        session, tab = self.show(agent, "/boxes")
        agent.call("recording.start", session=session)
        told = agent.call("page.click", tab=tab, x=10, y=250)["pauses_ms"]
        recording = agent.call("recording.stop", session=session)["recording"]
        steps = agent.call("recording.steps", recording=recording)["steps"]
        (click,) = [step for step in steps if step.get("command") == "page.click"]
        step = agent.call("recording.step", recording=recording, step=click["step"])
        self.assertEqual(step["result"]["pauses_ms"], told)
        self.assert_stops(service)

    def test_goes_along_a_path_in_a_menu(self):
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/menu")
        export, pdf = {"x": 280, "y": 45}, {"x": 400, "y": 315}

        def chosen():
            agent.call("page.click", tab=tab, **pdf)
            return agent.call("page.run", tab=tab, script="chosen")["value"]

        agent.call("page.move", tab=tab, path=[{"x": 140, "y": 15}, {"x": 140, "y": 45}])
        self.assertIn("Export", agent.call("page.move", tab=tab, read=True, **export)["text"])
        # Straight to it leads out of "Export" at its lower edge.
        agent.call("page.move", tab=tab, x=140, y=45)
        agent.call("page.move", tab=tab, **pdf)
        self.assertEqual(chosen(), 0)
        agent.call("page.move", tab=tab, path=[
            {"x": 140, "y": 15}, {"x": 140, "y": 45}, export, {"x": 310, "y": 45}, pdf])
        self.assertEqual(chosen(), 1)
        self.assert_stops(service)

    def test_scrolls_as_far_as_it_says(self):
        service = self.serve_api()
        agent = self.connect("agent")
        self.server.pages["/long"] = """<!doctype html><title>long</title>
<style>*{margin:0} #box{height:200px;width:300px;overflow:auto} #wide{width:5000px}</style>
<div id=box><div style="height:3000px">Box</div></div><div style="height:20000px" id=wide></div>"""
        _, tab = self.show(agent, "/long")
        seen = lambda: agent.call("page.run", tab=tab,
                                  script="[scrollX, scrollY, box.scrollTop].map(Math.round)")["value"]
        scroll = lambda **way: agent.call("page.scroll", tab=tab, **way)
        self.assertEqual(scroll(down=5000), {"down": 5000})
        self.assertEqual(seen(), [0, 5000, 0])
        self.assertEqual(scroll(down=-700, right=100), {"down": -700, "right": 100})
        self.assertEqual(seen(), [100, 4300, 0])
        high, view = agent.call(
            "page.run", tab=tab,
            script="[document.documentElement.scrollHeight, document.documentElement.clientHeight]"
        )["value"]
        self.assertEqual(scroll(down=1000000), {"down": high - view - 4300, "at_end": True})
        told = scroll(down=10)
        self.assertEqual((told["down"], told["at_end"]), (0, True))
        self.assertIn("Nothing has moved", told["note"])
        told = scroll(down=-1000000, read=True)
        self.assertEqual((told["down"], told["at_end"]), (view - high, True))
        # A box scrolls alone, and the page stays where it is.
        text = agent.call("page.read", tab=tab, full=True)["text"]
        ref = re.search(r"\[ref=(e\d+)\][^\n]*scroll", text)
        self.assertTrue(ref, text)
        self.assertEqual(scroll(ref=ref[1], down=1500), {"down": 1500})
        self.assertEqual(seen(), [100, 0, 1500])
        self.assertEqual(scroll(ref=ref[1], down=5000), {"down": 1300, "at_end": True})
        self.assertEqual(seen(), [100, 0, 2800])
        # This one goes to the start of the next part by itself, and stays there.
        self.server.pages["/parts"] = """<!doctype html><title>parts</title>
<style>*{margin:0} html{scroll-snap-type:y mandatory} p{height:100vh;scroll-snap-align:start}</style>
<p>1<p>2<p>3<p>4"""
        self.go(agent, tab, "/parts")
        part = agent.call("page.run", tab=tab, script="innerHeight")["value"]
        self.assertEqual(scroll(down=part * 2 // 3)["down"], part)
        self.assertEqual(agent.call("page.run", tab=tab, script="scrollY")["value"], part)
        self.assert_stops(service)

    def test_scroll_end_is_in_the_original_directions_after_another_round(self):
        self.server.pages["/grow"] = """<!doctype html><title>grow</title>
<style>*{margin:0} #wide{width:5000px;height:1400px}</style><div id=wide></div>
<script>addEventListener('scroll', () => wide.style.height = '2200px', {once:true})</script>"""
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/grow")
        told = agent.call("page.scroll", tab=tab, right=100, down=1000000)
        seen = agent.call("page.run", tab=tab, script=(
            "[scrollX, scrollY, document.documentElement.scrollHeight - "
            "document.documentElement.clientHeight]"))["value"]
        self.assertEqual(seen, [100, told["down"], told["down"]])
        self.assertEqual(told["right"], 100)
        self.assertNotIn("at_end", told, "there is still room to the right")
        self.assert_stops(service)

    def test_scrolls_boxes_with_a_negative_vertical_origin(self):
        self.server.pages["/reverse"] = """<!doctype html><title>reverse</title>
<style>*{margin:0} #box{height:200px;width:300px;overflow:auto;
display:flex;flex-direction:column-reverse} #inside{flex:none;height:1600px}</style>
<div id=box><div id=inside>Reverse</div></div>"""
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/reverse")
        text = agent.call("page.read", tab=tab)["text"]
        ref = re.search(r"\[ref=(e\d+)\][^\n]*scroll", text)[1]
        up = agent.call("page.scroll", tab=tab, ref=ref, down=-1000)
        self.assertEqual(up, {"down": -1000})
        self.assertEqual(agent.call("page.run", tab=tab, script="box.scrollTop")["value"], -1000)
        down = agent.call("page.scroll", tab=tab, ref=ref, down=5000)
        self.assertEqual(down, {"down": 1000, "at_end": True})
        self.assertEqual(agent.call("page.run", tab=tab, script="box.scrollTop")["value"], 0)
        self.assert_stops(service)

    def test_scrolls_vertical_writing_without_reversing_the_wrong_axis(self):
        self.server.pages["/vertical"] = """<!doctype html><title>vertical</title>
<style>*{margin:0} #box{height:100px;width:300px;overflow:auto;display:flex;
flex-direction:column-reverse;writing-mode:vertical-rl;direction:ltr;align-items:flex-start}
#inside{height:1000px;width:100px;flex:none}</style>
<div id=box><div id=inside>Vertical</div></div>"""
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/vertical")
        text = agent.call("page.read", tab=tab)["text"]
        ref = re.search(r"\[ref=(e\d+)\][^\n]*scroll", text)[1]
        down = agent.call("page.scroll", tab=tab, ref=ref, down=500)
        self.assertEqual(down, {"down": 500})
        self.assertEqual(agent.call("page.run", tab=tab, script="box.scrollTop")["value"], 500)
        up = agent.call("page.scroll", tab=tab, ref=ref, down=-1000)
        self.assertEqual(up, {"down": -500, "at_end": True})
        self.assertEqual(agent.call("page.run", tab=tab, script="box.scrollTop")["value"], 0)
        self.assert_stops(service)

    def test_draws_with_its_way(self):
        service = self.serve_api()
        agent = self.connect("agent")
        _, tab = self.show(agent, "/canvas")
        corners = [(100, 100), (700, 100), (400, 500), (100, 100)]
        agent.call("page.move", tab=tab, x=100, y=0)
        agent.call("page.move", tab=tab, path=[{"x": x, "y": y} for x, y in corners])
        points = [(a[0] + (b[0] - a[0]) * i // 50, a[1] + (b[1] - a[1]) * i // 50)
                  for a, b in zip(corners, corners[1:]) for i in range(50)]
        missing = agent.call("page.run", tab=tab, script=(
            f"{[list(point) for point in points]}.filter(([x, y]) => !isDrawn(x, y))"))["value"]
        self.assertEqual(missing, [])
        self.assertFalse(agent.call("page.run", tab=tab, script="isDrawn(400, 250)")["value"])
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

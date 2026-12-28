# A case for the PineCube

A 3D-printed case with two mounts: a stand for a shelf, and one that hangs from a ceiling or from the timber under a porch
roof. The infrared lights have their own small windows, away from the lens.

| Indoors | Under a porch roof |
|---|---|
| ![The case on its round stand](indoor.png) | ![The case hanging from its mount](outdoor.png) |

**Version 3 has not been printed yet.** The first front was printed, and its openings hid part of the infrared lights. Version 3
moves them closer to the lens. The parts fit together in the model, which leaves out the ribbon cables, but expect to adjust
something. If you print it, please open an issue and say how it went. The two pictures above still show the older front. Print
`case-front`, `lens-ring` and `lens-trim-open` first, to check that your board fits.

The case was drawn from scratch. The positions of the boards and connectors were measured in PINE64's own CAD files, and they
match the photo of the V1.2 board. None of their files are included.

| File in `print/` | Indoors | Outdoors |
|---|---|---|
| case-front | 1 | same one |
| lens-ring (print in black) | 1 | same one |
| lens-trim-open (print in black) | 1 | same one, until you add a cover |
| lens-cover-ring (print in black) | | optional, replaces lens-trim-open |
| indoor-back | 1 | |
| shelf-foot, shelf-arm | 1 each | |
| outdoor-back | | 1 |
| cable-seal-half-2-leads | | 2, with a PoE splitter |
| cable-seal-half-1-lead | | 2, with one network cable |
| splitter-cover | | 1, with a PoE splitter |
| screw-plate, eaves-arm | | 1 each |

The screw-plate also fits the shelf-arm, for an indoor wall or ceiling.

## Printing

White ASA, 0.2 mm layers, 4 walls, 30% infill, in an enclosed printer. Each file already lies on the face it prints on, and
is meant to print without supports, except lens-cover-ring, which needs them under its rim. Use a
brim on case-front and outdoor-back, because ASA warps.

The lens ring and the trim keep the infrared lights from shining sideways into the lens. White plastic lets some
infrared through, so print them in black, or paint them matt black. Don't use black PLA outdoors.

## Changes in version 3

![The new front, with its sensor window above the lens](front.png)

- The openings for the infrared lights reach 1.2 mm closer to the lens, so they no longer hide part of the lights.
- There is a window for the sensor marked "DIR SENSOR". It is probably a light sensor, but it
  didn't react to room light or a torch on the one board that was tested, and nothing in this repository uses it. Close the
  window with acrylic or tape in any case, to keep water out.
- `outdoor-back` has a loop for a safety cord. Its cable opening is now in the rear wall, 17 x 19 mm, with a new seal.
- There is a cover for a PoE splitter.
- `case-front` has a thin spot over the reset button.
- `lens-ring`, `lens-trim-open` and `lens-cover-ring` are slimmer. Don't mix the older ones with the new front.

## Screws and other parts

- 2 x M2x6 self-tapping: hold the PineCube's white frame, through the side with the hinge
- 4 x M3x12 self-tapping: hold the back
- 1 x M5x30, lock nut and 2 washers: the tilt hinge
- 2 x M4x12, nuts and thin washers for each mount: lock the direction. Longer screws would stick out of the plate.
- 3 x 4 mm countersunk stainless wood screws: hold the screw-plate
- 2 pieces of clear acrylic, 1 mm thick, 10.5 x 22.5 mm: windows over the infrared lights, glued in from the inside. They
  have no edge to rest on next to the lens, so glue the other three sides.
  Don't use one sheet across the lens and the lights, because it would reflect the infrared into the lens.
- 1 piece of the same acrylic, 10.5 x 6.3 mm: window over the light sensor
- Outdoors, a thin steel safety cord, up to 4 mm thick
- Optional lens cover: 1 clear glass or acrylic disc, 18 mm across and 1 to 1.5 mm thick
- 4 round rubber feet, 10 mm: for the shelf foot
- 1 small cable tie: around the groove of the cable seal
- 4 x 4 mm countersunk stainless wood screws, 25 to 30 mm long: hold the splitter-cover

## Putting it together

1. Glue in the lens ring and the three windows from the inside. Put black tape on the collar around the light sensor's window,
   on the sides that face the infrared lights, so that they don't trigger the sensor. Push the trim into the lens hole from
   the front, with a tiny dab of silicone if it's loose. Don't glue it, so that you can swap it later.
2. Put the SD card in, and tape or glue the speaker inside its rim. A small ring of soft foam around the
   microphone, against the front, keeps the speaker's sound out of it.
3. With the power off, slide the PineCube in from the back, with the buttons on the hinge side. Watch the flat ribbon cable
   at the side with the SD card. It sticks out about as far as the case wall, so it can rub on the wall and come loose. Fold
   it gently towards the boards first, without a sharp crease, and hold it there with a small piece of tape. Stop if anything
   catches. Then put in the two M2 screws.
4. Focus the lens before you close the case.
5. Outdoors: feed the plugs one at a time through the opening in the rear wall, and plug them in. Put the two seal halves
   around the leads from the inside, push them out through the opening and tie them. Fill the gaps with a little silicone.
6. Check that both ends of each ribbon cable are fully in and their latches closed, and switch the PineCube on to test it
   before you close the case. With the ribbon loose it has power but doesn't start. Unplug it, then screw on the back. Put M4 nuts into the plate or foot before you fix it, then add the arm and the hinge bolt.

The camera is one way up on the stand and the other way up when it hangs, so one of them shows the picture upside down. To turn
it, set `OPTIONS=-R` in `/etc/default/pinecam` on the board, then run `systemctl restart pinecam`.

The buttons and the SD card are only reachable with the case open. For the reset button, drill through the thin spot between
the hinge ears with a 2 mm drill, without the PineCube in the case, and push with something thin that isn't metal. Outdoors,
leave the spot closed, because it is on top.

## Adding the clear lens cover later

The case stays closed. Pull out lens-trim-open, seal the disc into lens-cover-ring with a thin line of clear silicone, and
push that ring into the same hole. Focus the lens first, and check that it doesn't touch the disc: there is about 1.2 mm
between them in the model.

![The cover ring with its disc, fitted](lens-cover.png)

## Outdoors

- The case keeps drips off and drains downwards. It isn't waterproof, and is only meant for a place under a roof.
- The PineCube's network socket only takes **passive power, 4 to 18 V**. A 48 V injector that is always on can destroy it.
  With a normal PoE switch, use a splitter that gives 5 V on a micro-USB plug, and see below.
- Let the leads hang in a loop that is lower than the opening in the rear wall, so that water drips off before the case.
- The lens sits about 12 cm below the surface that the plate is screwed to.
- Screw into solid timber, not plastic cladding.
- Run the safety cord through the loop on `outdoor-back` to its own screw in the timber, not to the plate. It is there in case
  the hinge or the plate fails. Its strength was not tested either.
- The two small screws for the PineCube's frame are on top when the case hangs. Seal their holes with a dab of silicone.
- The camera hangs over people, and the mount's strength was not tested. Pull firmly on it before you rely on it.

## The cover for a PoE splitter

| The cover, seen from above, with the splitter as a plain block | The rear opening, with one half of the seal |
|---|---|
| ![The splitter cover](splitter-cover.png) | ![The outdoor back](outdoor-back.png) |

It holds a splitter of 82.3 x 28.5 x 23.1 mm with a network socket at one end, and a network lead and a micro-USB lead at the
other. The leads are 155 mm long, up to the plugs. Measure yours first, because the cover only has about 1 mm to spare.

1. Put the splitter in the cover from above, with the two leads through the wide slot. Plug in the network cable. There is
   room for the plug, and the cable leaves through the narrow slot or straight up into the roof.
2. Screw the open side against the timber, behind the camera, with the wide slot towards it. That end of the cover should be
   90 mm from the centre of the screw-plate.
3. Tilt the camera at least 15 degrees down. In the model the leads then need about 125 mm of their 155 mm. Level, they need
   about 147 mm, which leaves almost nothing for the drip loop. Check that they stay loose before you tighten the hinge.

The splitter gets warm, so the cover has holes in the bottom and the sides. Keep them open. It isn't waterproof either.

## Change it

`solidcraft/` has the design files, for SolidCraft. The green block in `pinecube-case.sc` is a simple stand-in for the
PineCube, to check the fit, and `pinecube-mounts.sc` has one for the splitter. Other CAD programs can open the `.3mf` files, as meshes.

## Licence

[GPL-2.0](../LICENSE), like the rest of this repository. You may print it, change it, share it and sell it, on that licence's
terms.

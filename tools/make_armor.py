"""Armour art for make_item_textures.py. Model coordinates in milliblocks,
in the rest pose of models/player.ftm. Each group follows one player bone."""
from pathlib import Path

# Ink, six metal values, and three accent values (leather, garnet, sapphire).
PALETTES = {
    "iron": "202431 394052 566178 78879b a3b2c1 cfdce2 f9ffff 63372c b86a36 ffc369",
    "golden": "401c24 793324 b25a1d de8920 ffbf32 ffe471 fffbc2 701737 d72844 ff8480",
    "diamond": "101831 192956 20497c 157d99 11bfbe 55f5dc defffa 312461 6154cf b4a4ff",
}


def mirror(rows):
    # Draw the left half, dim the reflections on the right edge.
    shade = str.maketrans("6549", "5438")
    return [r + r[::-1].translate(shade) for r in rows.split()]


# Half silhouettes, top to bottom. Dots cut out the neckline and leg gaps.
ICONS = {
    "iron": (
        "......00 ....0056 ...06542 ..065542 ..054443 .0665555 .0293221 ..0520.. ..0410.. ..0320.. ..00....",
        "..000... .0654000 06554321 05924555 03205444 .0044433 ...03444 ...05222 ...02444 ...05532 ...03222 ...00000",
        "..000000 ..059555 ..027779 ..043222 ..054443 ..044300 ..03210. ..05540. ..04930. ..02220. ..00000.",
        "..00000. ..06540. ..02790. ..04430. ..04320. .055550. 0654440. 0443320. 0111110. .00000.."),
    "golden": (
        ".......0 ..0...06 .060.064 .0540543 ..066597 ..045588 ..063222 ..0520.. ..0430.. ..0320.. ...020.. ....0...",
        ".00..... 065000.. 05465500 .0442553 ..058258 ..034539 ...05528 ...04352 ...02444 ..054333 ..032555 ...00032 ......00",
        "..000000 .0655555 .0422298 .0553477 ..044552 ..053400 .043230. .035540. ..04230. ..0320.. ...00...",
        ".0...... 060.00.. 0540540. .055930. ..04320. ..05540. ..03220. .065540. 0543340. 0332220. .00000.."),
    "diamond": (
        ".00..... .060..00 .0540056 ..045654 ..034544 .0552498 .0435127 ..034500 ...0520. ...0430. ....020. .....0..",
        "..0..... .060.... .0550000 06545123 05434554 .0325549 ..015498 ...05378 ...03417 ...04351 ...02345 ....0123 .....000",
        "...00000 ..065445 ..043198 ..055417 ...04451 ..065430 .054320. .034950. ..02430. ...0120. ....00..",
        "....00.. ...0650. ..05540. .054230. ..03980. ..05430. ...0420. ..05540. .065440. 0543320. 0211120. .00000.."),
}

# Tiles have independent dimensions so a narrow strap gets a few rows of
# pixels and the breastplate gets a full design. Front faces look toward +Z.
def tiles(tier):
    art = {
        "plate": "556655544443 455544433332 354444333322 344443333222 233333322221 122222211111",
        "side": "55544443 34443332 34333222 23332222 22222111 11111110",
        "back": "344444444443 234432234432 123321123321 322211112223 432217712234 343217712343 234327723432 123432234321 112344443211 221122221122",
        "top": "344455544433 445556655443 455565554443 455555544433 455554444333 455544443332 344444433332 344443333322 233333322221 222222211111",
        "sole": "11111111 23322332 11111111 12211221 01100110 12211221 11111111 23322332 11111111",
        "lining": "111211 100101 011010 100101",
        "rim": "665555444433 544443333322 222221111111",
        "gem": "2592 5988 3887 2771",
        "strap": "78888777 87777771 71111111",
        "ridge": "6554 5443 5443 4432 4432 3321",
    }
    if tier == "iron":
        art.update(
            brow="455544355344 344443244233 666555555544 293339333392 111111111111",
            chest="25443221 45654431 35465542 29444555 24444444 13444333 12333322 45222211 24555444 22333333 45522222 33455554",
            shoulder="45555443 56554443 45444332 39233292 12222221 55554443 23333332",
            leg="344433 292292 211112 544433 444332 433322 221111 555443 392292 233322",
            belt="98879998 77779412 11119888",
            toe="55665543 45444332 29233292 22222221")
    elif tier == "golden":
        art.update(
            brow="654434434456 465456654564 234598895432 545487785445 322233332223",
            chest="54652117 45565217 34556527 23445652 52344569 45234459 34523458 23452447 52345234 45234452 34523345 12345233",
            shoulder="65554443 45654432 34565432 23456543 17234565 18712344 17777122",
            leg="654432 456542 345654 234456 712344 871123 778771 237778 542377 455422",
            belt="65445565 23443298 11223587",
            toe="65546554 45655443 23443332 12222221")
    else:
        art.update(
            brow="654433334456 465413314564 345529925543 234518815432 123427724321",
            chest="65432111 56543211 45654322 34555435 23455459 12344598 51234588 45123587 34512457 23451245 12345124 71234512",
            shoulder="16554321 35665432 44555432 34554423 23443234 12332345 71223451",
            leg="655421 455532 345543 234553 123445 521344 452133 345211 234591 123481",
            belt="55432155 34521988 12345777",
            toe="65543554 45545443 34544332 22333221")
    return {k: mirror(v) if k in ("belt", "chest") else v.split() for k, v in art.items()}


def model(tier, uv):
    parts = {}

    def box(bone, x, y, z, front, side="side", back=None, top="top", bottom="lining"):
        vertices = parts.setdefault(bone, [])
        # Corners in xyz bit order. Each face starts at its bottom left.
        for normal, corners, tile in (
            ((0, 0, 1), "1573", front), ((0, 0, -1), "4026", back or side),
            ((1, 0, 0), "5467", side), ((-1, 0, 0), "0132", side),
            ((0, 1, 0), "3762", top), ((0, -1, 0), "0451", bottom),
        ):
            u, v, r, b = uv[tile]
            if bone.endswith("_l") and normal[2]:
                u, r = r, u
            coords = [(u, b), (r, b), (r, v), (u, v)]
            for index in (0, 1, 2, 0, 2, 3):
                n = int(corners[index])
                pos = (x[n >> 2], y[(n >> 1) & 1], z[n & 1])
                values = [c / 1000 for c in pos] + list(normal) + list(coords[index])
                vertices.append(" ".join(f"{c:.7g}" for c in values))

    iron, gold = tier == "iron", tier == "golden"
    head, body = "helmet_head", "chestplate_body"
    box(head, (-234, 234), (1705, 1852), (-230, 230), "brow", "plate", "plate")
    box(head, (-220, 220), (1550, 1710), (-224, -184), "side", "ridge", "plate")
    box(body, (-267, 267), (919, 1432), (-149, 154), "chest", "side", "back")
    box("leggings_body", (-265, 265), (748, 932), (-144, 146), "belt", "strap", "strap")
    if iron:
        # Comb, projecting visor and overlapping waist lames.
        box(head, (-36, 36), (1845, 1895), (-208, 212), "ridge", "rim", top="ridge")
        box(head, (-242, 242), (1698, 1746), (199, 266), "rim", "ridge")
        box(body, (-276, 276), (883, 985), (-158, 163), "rim", "rim")
    elif gold:
        # Crown with a central garnet and a hanging point on the cuirass.
        box(head, (-54, 54), (1774, 1920), (184, 246), "gem", "ridge")
        box(head, (-26, 26), (1910, 1970), (190, 239), "ridge")
        box(body, (-64, 64), (1098, 1246), (150, 182), "gem", "ridge")
        box(body, (-102, 102), (855, 933), (-152, 162), "rim")
    else:
        box(head, (-72, 72), (1680, 1810), (211, 251), "gem", "ridge")
        box(body, (-85, 85), (1020, 1310), (141, 181), "ridge")
        box(body, (-54, 54), (1120, 1250), (178, 204), "gem")

    for suffix in ("l", "r"):
        def span(a, b):
            return (a, b) if suffix == "l" else (-b, -a)

        arm = "chestplate_arm_" + suffix
        leg = "leggings_leg_" + suffix
        boot = "boots_leg_" + suffix
        box(head, span(166, 226), (1524 if gold else 1570, 1715), (-208, 222), "ridge", "shoulder")
        box(arm, span(230, 466), (1150, 1442), (-122, 122), "shoulder", "shoulder")
        box(leg, span(1, 259), (276, 768), (-133, 134), "leg", "leg")
        box(boot, span(0, 268), (34, 302), (-143, 148), "shoulder", "side")
        box(boot, span(0, 271), (0, 52), (-151, 196), "lining", "lining", bottom="sole")
        if iron:
            box(arm, span(222, 487), (1280, 1460), (-137, 137), "shoulder", "shoulder")
            box(leg, span(21, 242), (301, 454), (125, 165), "shoulder")
            box(boot, span(2, 266), (45, 154), (114, 191), "toe")
        elif gold:
            box(head, span(156, 228), (1840, 1950), (136, 222), "ridge", "plate")
            box(arm, span(236, 503), (1340, 1460), (-139, 139), "rim", "rim")
            box(arm, span(438, 530), (1444, 1520), (-114, 114), "ridge", "plate")
            box(leg, span(165, 280), (445, 725), (-142, 145), "leg", "leg")
            box(boot, span(1, 279), (226, 328), (-155, 159), "brow", "rim")
            box(boot, span(15, 253), (43, 122), (134, 212), "toe")
        else:
            # Stepped crystal fins echo the chevrons in the inlay.
            for i in range(2):
                box(head, span(202 + 42*i, 262 + 42*i), (1740 + 96*i, 1890 + 96*i),
                    (-110 + 10*i, 110 - 10*i), "ridge", "shoulder")
                box(arm, span(286 + 84*i, 480 + 25*i), (1250 + 130*i, 1465 + 65*i),
                    (-145 + 8*i, 145 - 8*i), "shoulder", "shoulder")
            box(leg, span(48, 211), (305, 504), (130, 172), "gem")
            box(boot, span(124, 282), (161, 362), (-150, 152), "leg", "shoulder")
            box(boot, span(18, 251), (38, 169), (136, 195), "toe")

    lines = ["ftm 1", f"texture {tier}_armor.png"]
    for name, vertices in parts.items():
        lines.append(f"part {name} - 0 0 0 {len(vertices)}")
        lines.extend(vertices)
    Path(f"models/{tier}_armor.ftm").write_text("\n".join(lines) + "\n")


def generate(png):
    for tier, colors in PALETTES.items():
        palette = {str(i): (*bytes.fromhex(c), 255) for i, c in enumerate(colors.split())}
        palette["."] = (0, 0, 0, 0)
        for piece, rows in zip(("helmet", "chestplate", "leggings", "boots"), ICONS[tier]):
            icon = mirror(rows)
            assert all(len(row) == 16 for row in icon)
            pad = (16 - len(icon)) // 2
            icon = ["." * 16] * pad + icon + ["." * 16] * (16 - pad - len(icon))
            png(f"textures/items/{tier}_{piece}.png", [[palette[c] for c in row] for row in icon])

        atlas = [[palette["0"]] * 64 for _ in range(64)]
        uv = {}
        for i, (name, rows) in enumerate(tiles(tier).items()):
            x, y = 16 * (i % 4), 16 * (i // 4)
            w, h = len(rows[0]), len(rows)
            assert w <= 16 and h <= 16 and all(len(row) == w for row in rows)
            for j, row in enumerate(rows):
                atlas[y + j][x:x+w] = [palette[c] for c in row]
            uv[name] = tuple(v / 64 for v in (x, y, x + w, y + h))
        png(f"models/{tier}_armor.png", atlas)
        model(tier, uv)

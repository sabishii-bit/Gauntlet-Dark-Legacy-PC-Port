# Ambush

This add-on brings one stage list. While its level is played, walkers arrive in waves: a first group, a stronger group that comes twice, and one that comes only when at least two people play.

`addon.json` names the list and gives the enemy a name of its own, `walker`. `shared/stages.json` says when the walkers arrive, how many and where.

## Choosing a point

- `point` is where the first walker of a group stands. The row runs away from the point: each further walker stands behind the one before it.
- `yaw` is the way they face, in degrees. At 0 they face along the third number of `point`, at 90 along the first.
- Walls are not tested, and neither is what stands in the level, such as a barrel or a chest. A point near one of them, or a long row, can put a walker inside it or behind it. Choose open ground, and choose `yaw` so that the row has room behind the point.
- The floor is tested. A walker without a floor under it does not arrive.
- In the game, the console word `position` prints the three numbers of the place where you stand.

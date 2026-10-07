# Measured SID filter cutoff curves

The cutoff frequency of real 6581 and 8580 chips against the FC register, measured by the
C64 community in 2008-2009 for Antti Lankila's resid-fp. flipSID compiles these files in
for its filter curve graphs (DESIGN §5, #248), next to the curves its engines play.

## Source

Antti Lankila's public SVN for sidplay-residfp (today's libsidplayfp project on
SourceForge), `trunk/fc-curves/`, at r246 (2010-12-06):
<https://svn.code.sf.net/p/sidplay-residfp/code/trunk/fc-curves/>. The files are unchanged
copies of the ones listed below; the folders are the contributors'.

| Folder | Measured by | Files |
|---|---|---|
| `alankila/` | Antti Lankila | 6581R4AR 3789; 6581R2 3984, two runs |
| `grue/` | Grue | 6581R4AR |
| `KruLLo/` | KruLLo | 6581 |
| `lord_nightmare/` | Lord Nightmare | 6581R3 4285, 6581R3 4485 (redone), 6581R4 1986S |
| `nata/` | Nata | 6581R2 2083 |
| `Trurl_Ext/` | Trurl/Extend | 6581 0784, 3384, R3 0486S, R3 4885, R4AR 3789, R4AR 4486 (marked unreliable); 8580R5 1489, 3691 |
| `ZrX-oMs/` | ZrX/oMs | 6581R2 0384, 1984, 3684; 6581R3 3985; 6581R4AR 2286 |
| `resid/` | (reSID's own curves) | the 6581 and 8580 curves of Dag Lem's reSID 0.16, as references |

`render-all.gnuplot` is the project's own plot of the 6581 curves, with its labels for the
filter styles (Follin-style ... Extreme filter), which flipSID's graph draws too.

Each `.txt` file holds lines of `<FC> <cutoff in Hz>`, FC in 0-2047 (mostly every 8th
value), and `#` comments. A cutoff of 0 is a point that failed to measure.

## Licence

None of the files carries a licence or copyright notice of its own. They were published
by their author in the public tree of the sidplay-residfp project, which is licensed under
the GNU General Public License version 2 (the project's code derives from reSID and
sidplay2, both GPL), with nothing marking them as an exception. flipSID uses them on that
basis, under GPL-2.0-or-later like the rest of the program.

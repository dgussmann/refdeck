# RefDeck Setup - Ableton Live control surface script.
# Places or removes RefDeck Send on your tracks when RefDeck asks (Phasing page > Add sends to tracks),
# and reports each track's fader level and mute state so RefDeck's phasing analysis matches what you hear.
#
# Install: copy this folder to ~/Music/Ableton/User Library/Remote Scripts/RefDeckSetup (Install.command does it),
# restart Live, then Settings > Link, Tempo & MIDI > Control Surface: RefDeckSetup (Input: None, Output: None).

from .RefDeckSetup import RefDeckSetup


def create_instance(c_instance):
    return RefDeckSetup(c_instance)

import { FenderTB } from '../Fender/FenderTB';
import { Tapers, PotRole } from '~/utils/components';

export class MatchlessDC30 extends FenderTB {
  static definition() {
    return {
      id: 'dc30',
      name: 'Peerless 30',
      schematic: 'FenderTB',
      components: {
        RIN: 70e3,
        RL: 1e6,
        RB: 1e6,
        RM: 18e3,
        RT: 220e3,
        R1: 10e3,
        C1: 56e-12,
        C2: 22e-9,
        C3: 22e-9
      },
      controls: {
        RB: {
          taper: Tapers['10A'],
          role: PotRole.VR
        },
        RT: Tapers.Linear
      }
    };
  }
}

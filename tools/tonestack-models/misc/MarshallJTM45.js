import { FenderTMB } from '../Fender/FenderTMB';
import { Tapers, PotRole } from '~/utils/components';

export class MarshallJTM45 extends FenderTMB {
  static definition() {
    return {
      id: 'b45',
      name: 'Brit 45',
      schematic: 'FenderTMB',
      components: {
        RIN: 1e3,
        RL: 1e6,
        RB: 1e6,
        RM: 25e3,
        RT: 250e3,
        R1: 56e3,
        C1: 270e-12,
        C2: 22e-9,
        C3: 22e-9
      },
      controls: {
        RB: {
          taper: Tapers['10A'],
          role: PotRole.VR
        },
        RM: Tapers.Linear,
        RT: Tapers.Linear
      }
    };
  }
}

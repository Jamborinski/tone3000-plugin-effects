import { FenderTMB } from '../Fender/FenderTMB';
import { Tapers, PotRole } from '~/utils/components';

export class BognerEcstasy extends FenderTMB {
  static definition() {
    return {
      id: 'bgn',
      name: 'Bogged OD',
      schematic: 'FenderTMB',
      components: {
        RIN: 1e3,
        RL: 1e6,
        RB: 1e6,
        RM: 25e3,
        RT: 250e3,
        R1: 33e3,
        C1: 470e-12,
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

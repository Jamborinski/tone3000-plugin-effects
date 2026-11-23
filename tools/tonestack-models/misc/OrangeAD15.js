import { FenderTMB } from '../Fender/FenderTMB';
import { Tapers, PotRole } from '~/utils/components';

export class OrangeAD15 extends FenderTMB {
  static definition() {
    return {
      id: 'ad15',
      name: 'Tangy 15',
      schematic: 'FenderTMB',
      components: {
        RIN: 38e3,
        RL: 1e6,
        RB: 250e3,
        RM: 25e3,
        RT: 250e3,
        R1: 68e3,
        C1: 150e-12,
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

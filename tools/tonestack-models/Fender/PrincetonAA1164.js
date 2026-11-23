import { FenderTB } from './FenderTB';
import { Tapers, PotRole } from '~/utils/components';

export class PrincetonAA1164 extends FenderTB {
  static definition() {
    return {
      id: 'prn',
      name: 'BF PRN',
      schematic: 'FenderTB',
      components: {
        RIN: 38e3,
        RL: 1e6,
        RB: 250e3,
        RM: 6.8e3,
        RT: 250e3,
        R1: 100e3,
        C1: 250e-12,
        C2: 100e-9,
        C3: 47e-9
      },
      controls: {
        RB: {
          taper: Tapers['10A'],
          role: PotRole.VR
        },
        RT: Tapers['10A']
      }
    };
  }
}

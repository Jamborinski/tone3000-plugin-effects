import { FenderTMB } from '../Fender/FenderTMB';
import { Tapers, PotRole } from '~/utils/components';

export class SoldanoSLO100 extends FenderTMB {
  static definition() {
    return {
      id: 'slo',
      name: 'Super Hi-Gain',
      schematic: 'FenderTMB',
      components: {
        RIN: 1e3,
        RL: 1e6,
        RB: 1e6,
        RM: 25e3,
        RT: 250e3,
        R1: 47e3,
        C1: 470e-12,
        C2: 20e-9,
        C3: 20e-9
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

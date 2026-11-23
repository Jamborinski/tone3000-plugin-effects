import { BaseTonestack } from '../BaseTonestack';
import { Tapers, PotRole } from '~/utils/components';

export class AmpegSVT extends BaseTonestack {
  static definition() {
    return {
      id: 'svt',
      name: 'Amped Bass',
      schematic: 'AmpegSVT',
      components: {
        RIN: 30e3,
        RL: 1e6,
        R1: 220e3,
        R2: 22e3,
        R3: 120e3,
        CB1: 1e-9,
        CB2: 1e-8,
        CT1: 47e-12,
        CT2: 470e-12,
        RB: 1e6,
        RT: 1e6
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

  calculateCoefficients(controlValues) {
    const {
      RIN, RL, R1, R2, R3, CB1, CB2, CT1, CT2, RB1, RB2, RT1, RT2
    } = this.extractCoefficientVariables(controlValues);

  const t0 = 5.0e+32*RB1;
  const t1 = RB2*RT2;
  const t2 = RB1*RB2;
  const t3 = RB1*RT1;
  const t4 = RB1*RT2;
  const t5 = RB2*RT1;
  const t6 = RT1*RT2;
  const t7 = RB2*t3;
  const t8 = RB1*t1;
  const t9 = RB1*t6;
  const t10 = RT1*t1;
  const t11 = t1*t3;
  const denA = 5.0e+32*RB1*RB2 + 5.0e+32*RB1*RT2 + 5.71e+38*RB1 + 5.0e+32*RB2*RT2 + 6.85e+38*RB2 + 1.36e+38*RT2 + 1.5507e+44;
  const denB = 2.35e+23*RB1*RB2*RT1 + 5.735e+24*RB1*RB2*RT2 + 6.654205e+30*RB1*RB2 + 2.35e+23*RB1*RT1*RT2 + 2.6837e+29*RB1*RT1 + 1.93575e+29*RB1*RT2 + 1.9258211e+35*RB1 + 2.35e+23*RB2*RT1*RT2 + 3.2195e+29*RB2*RT1 + 1.471155e+30*RB2*RT2 + 1.6458797e+36*RB2 + 6.392e+28*RT1*RT2 + 7.28829e+34*RT1 + 1.552551e+34*RT2 + 1.00226654e+40;
  const denC = 2585000000000000.0*RB1*RB2*RT1*RT2 + 3.01702635e+21*RB1*RB2*RT1 + 2.05828135e+21*RB1*RB2*RT2 + 2.02133215e+27*RB1*RB2 + 7.529635e+19*RB1*RT1*RT2 + 7.48296917e+25*RB1*RT1 + 1.71409517e+25*RB1*RT2 + 1.00697171e+31*RB1 + 6.5057635e+20*RB2*RT1*RT2 + 7.32696959e+26*RB2*RT1 + 1.59454409e+26*RB2*RT2 + 1.00339313e+32*RB2 + 3.0844267e+24*RT1*RT2 + 4.98089738e+29*RT1 + 4.32482438e+29*RT2 + 1.1226138e+34;
  const denD = 764339850000.0*RB1*RB2*RT1*RT2 + 7.52164876e+17*RB1*RB2*RT1 + 1.75608826e+17*RB1*RB2*RT2 + 1.0080983e+23*RB1*RB2 + 3084426700000000.0*RB1*RT1*RT2 + 4.98089738e+20*RB1*RT1 + 4.32482438e+20*RB1*RT2 + 1.1226138e+25*RB1 + 30844267000000000.0*RB2*RT1*RT2 + 4.98089738e+21*RB2*RT1 + 4.32482438e+21*RB2*RT2 + 1.1226138e+26*RB2;
  const denE = 30844267.0*RB1*RB2*RT1*RT2 + 4980897380000.0*RB1*RB2*RT1 + 4324824380000.0*RB1*RB2*RT2 + 1.1226138e+17*RB1*RB2;
  const numA = 5.0e+38*RB2 + 1.1e+43;
  const numB = 5.235e+29*RB1*RB2 + 2.35e+28*RB1*RT2 + 1.4337e+34*RB1 + 2.35e+29*RB2*RT1 + 2.35e+28*RB2*RT2 + 1.1799e+35*RB2 + 5.17e+33*RT1 + 5.687e+33*RT2 + 7.9618e+38;
  const numC = 2.46045e+20*RB1*RB2*RT1 + 2.69545e+20*RB1*RB2*RT2 + 1.5136e+26*RB1*RB2 + 1.1045e+19*RB1*RT1*RT2 + 6.73839e+24*RB1*RT1 + 7.25539e+24*RB1*RT2 + 7.9618e+29*RB1 + 1.1045e+19*RB2*RT1*RT2 + 5.54553e+25*RB2*RT1 + 6.06253e+25*RB2*RT2 + 7.9618e+30*RB2 + 2.67289e+24*RT1*RT2 + 3.742046e+29*RT1 + 3.742046e+29*RT2;
  const numD = 121495000000.0*RB1*RB2*RT1*RT2 + 71139200000000000.0*RB1*RB2*RT1 + 76309200000000000.0*RB1*RB2*RT2 + 7.9618e+21*RB1*RB2 + 2672890000000000.0*RB1*RT1*RT2 + 3.742046e+20*RB1*RT1 + 3.742046e+20*RB1*RT2 + 26728900000000000.0*RB2*RT1*RT2 + 3.742046e+21*RB2*RT1 + 3.742046e+21*RB2*RT2;
  const numE = 26728900.0*RB1*RB2*RT1*RT2 + 3742046000000.0*RB1*RB2*RT1 + 3742046000000.0*RB1*RB2*RT2;

  return [
    [numA, numB, numC, numD, numE],
    [denA, denB, denC, denD, denE]
  ];
  }
}
